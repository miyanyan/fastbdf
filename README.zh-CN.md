<img src="docs/assets/fastbdf.svg" width="72" height="72" alt="fastbdf">

# fastbdf

**面向 C++20 和 NumPy 的 EDF/BDF 生理信号读写库。** 按时间窗读取混合采样率的记录，按记录块写入新文件，并保留原始数字码、标定信息和事件时间。

[![PyPI](https://img.shields.io/pypi/v/fastbdf?label=PyPI)](https://pypi.org/project/fastbdf/)
[![Python versions](https://img.shields.io/badge/Python-3.10%2B-315a70)](https://pypi.org/project/fastbdf/#files)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-315a70)](docs/cpp-usage.md)
[![Interop CI](https://github.com/miyanyan/fastbdf/actions/workflows/interop.yml/badge.svg?branch=main)](https://github.com/miyanyan/fastbdf/actions/workflows/interop.yml)
[![Wheels](https://github.com/miyanyan/fastbdf/actions/workflows/wheels.yml/badge.svg?event=push)](https://github.com/miyanyan/fastbdf/actions/workflows/wheels.yml)
[![License](https://img.shields.io/badge/license-Apache--2.0-315a70)](LICENSE)

[English](README.md) · **简体中文** · [Python 指南](docs/python-usage.zh-CN.md) · [C++ 指南](docs/cpp-usage.md) · [基准测试](#基准测试) · [更新日志](CHANGELOG.md)

- **保留各通道的采样率。** 同一秒的时间窗可以返回 256 个脑电样本和 1 个温度样本，各自保留原始单位。支持按标签或索引选择通道。
- **复用输出内存。** 直接读入 NumPy 数组或已有的 C++ 缓冲区。可以按文件偏移读取，也可以对已录完的文件建立内存映射，反复读取短片段。
- **记录事件与触发码。** EDF+/BDF+ 注释可保存 UTF-8 标签和可选持续时间。BioSemi Status 通道可保存与采样点对齐的触发码。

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

创建一秒钟的 BDF+ 录制，写入两种采样率的波形和一条文本事件。两个示例都会在当前目录创建或覆盖 `example.bdf`。

### Python

```python
import fastbdf
import numpy as np

signals = [
    fastbdf.Signal("EEG", sample_rate_hz=4, unit="uV"),
    fastbdf.Signal("Temp", sample_rate_hz=1, unit="C"),
]
info = fastbdf.RecordingInfo(signals, format=fastbdf.Format.bdf_plus)
with fastbdf.Writer("example.bdf", info) as writer:
    writer.write_signals([np.array([-200, 0, 200, 400], np.int32), np.array([20], np.int16)])
    writer.add_event(0.25, "stimulus")

with fastbdf.Reader("example.bdf") as reader:
    eeg, temp = reader.read_physical_window(["EEG", "Temp"], start_s=0, stop_s=1)
    assert (eeg.size, temp.size) == (4, 1)
    assert reader.events[0].text == "stimulus"
```

`read_digital` 返回整数数字码，`read_physical` 返回标定后的物理值。关键字参数 `mapped` 决定本次打开文件后的读取方式。

| Python 调用 | 文件访问方式 |
| --- | --- |
| `Reader(path)` 或 `Reader(path, mapped=False)` | 每次都按文件偏移读取，连续短读也使用同一方式。 |
| `Reader(path, mapped=True)` | 在打开时建立只读内存映射，适合反复读取已录完文件中的短片段。请在 Reader 关闭前保持文件内容和长度不变。 |

[Python 与 NumPy 指南](docs/python-usage.zh-CN.md)

### C++

使用 CMake 和 C++20 工具链，在仓库根目录构建并运行 [C++ 示例](examples/quickstart.cpp)。示例会输出 `4 EEG samples, 1 temperature sample, stimulus`。通过 CTest 运行时，录制文件保存在 `build/examples/`。

```sh
cmake -S examples -B build/examples
cmake --build build/examples --config Release
ctest --test-dir build/examples -C Release -V
```

```cpp
#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <optional>
#include <vector>

#include <fastbdf/fastbdf.hpp>

int main()
{
    using namespace std::chrono_literals;
    fastbdf::RecordingInfo info{.format = fastbdf::Format::bdf_plus};
    info.record_duration = 1s;
    info.add_signal({.label = "EEG", .unit = "uV", .samples_per_record = 4});
    info.add_signal({.label = "Temp", .unit = "C", .samples_per_record = 1});

    auto writer = fastbdf::Writer::create("example.bdf", info);
    writer.write_record(std::array<std::int32_t, 5>{-200, 0, 200, 400, 20});
    writer.add_annotation({250ms, std::nullopt, "stimulus"});
    writer.finish();

    fastbdf::Reader reader("example.bdf");
    auto ids = reader.select_unique({"EEG", "Temp"});
    std::vector<std::vector<double>> rows;
    reader.read_physical_into(ids, {0s, 1s}, rows);
    const auto& event = reader.annotations().at(0);
    std::cout << rows.at(0).size() << " EEG samples, " << rows.at(1).size() << " temperature sample, " << event.text
              << '\n';
    return rows[0].size() == 4 && rows[1].size() == 1 && event.text == "stimulus" ? 0 : 1;
}
```

C++ 按时间窗读取时，调用方须提供输出缓冲区。`read_physical_into` 的每行元素为 `float` 或 `double`，`read_digital_into` 的每行元素为 `std::int32_t`。传入空 vector 时，Reader 会按请求顺序为每个通道调整行长。连续读取各行长度相同的窗口时，复用同一个 vector 就能省去样本缓冲区的重复分配和清零。已有存储也可以按通道组织为可写 span，再以 `std::span` 传入，每行长度须等于该通道在窗口内的样本数。

当各通道在窗口内的样本数相同，可向 `read_physical_into` 直接传入 `fastbdf::MatrixView<double>::row_major(buffer, channels, samples)`。按采样点交错存储时用 `column_major`，有填充或需要写入子矩阵时用 `strided(buffer, channels, samples, channel_stride, sample_stride)`。两个步长均以元素为单位。各通道样本数不同时使用逐通道输出。

在 C++ 中，第三个构造参数默认为 `fastbdf::FileAccess::positional`。要映射已录完的文件，使用 `fastbdf::Reader reader(path, fastbdf::AnnotationMode::lazy, fastbdf::FileAccess::mapped);`。写入时调用 `finish()` 回填记录数和事件。

## 基准测试

写入 491,520 个 float64 样本，fastbdf 的中位耗时为 **EDF 0.80 ms、BDF 1.01 ms**，同场 edfio 分别为 1.00 ms 和 2.58 ms。六个库写入相同的 16 通道、256 Hz、120 秒记录，从配置通道开始计时，包含编码和关闭文件。测试使用源码版本 `f38c255`，运行在 Ryzen 7 9700X 和 Ubuntu 24.04（WSL2）上。

![六个库写入 EDF、BDF 的毫秒耗时，以及 Linux 和 Windows 上 fastbdf 量化优化前后的耗时。](docs/assets/benchmark-zh.png)

单独对比量化改动时，新旧版本逐轮交替运行，每个平台、版本和格式各测 30 次。两个版本的 `write_signals` 都已支持合批。**Linux 上 EDF、BDF 的写入速度分别提升到原来的 2.31 倍、1.90 倍，Windows 上为 1.47 倍、1.50 倍。** C++ 逐条调用 `write_record` 写入 1,024 条记录时，Linux 上 EDF 耗时从 9.85 降至 7.46 ms，BDF 从 10.61 降至 8.79 ms。[Python 交替测量数据](docs/results/2026-12-09/quantization/write-pairs.json) · [原生 C++ 测量数据](docs/results/2026-12-09/quantization/native-write.json)

<details>
<summary>打开文件与读取数据 · 六个场景</summary>

![各库打开 EDF、BDF，读取前 10 秒、全量波形、随机片段和注释的耗时。](docs/assets/benchmark-reads-zh.png)

一次随机读取会话包括打开文件、读取 64 个各含 64 个数字码的窗口、关闭文件。BioSig 在首次请求数字码时解码整份记录，edfio 在打开 BDF 时载入样本。MNE 的接口返回标定后的物理值，因此两个数字码场景留空。Plus 注释场景读取 120 个事件的文本、起点和持续时间。

</details>

<details>
<summary>六库全部场景 · 详细耗时</summary>

除随机请求外，表中均为热缓存下 30 次测量的中位数，单位为**毫秒**。随机请求按每库、每格式的 1,920 次请求计算 P95，单位为**微秒**。所有参与计时的波形读写均逐样本校验。

| 格式 | 场景 | fastbdf | edfio | pyEDFlib | MNE | EDFlib | BioSig |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| EDF | 打开并关闭 | 0.023 | 0.134 | 0.021 | 0.770 | 0.040 | 0.138 |
| EDF | 前 10 秒 | 0.161 | 0.490 | 1.080 | 1.370 | 1.142 | 0.356 |
| EDF | 全量读取 | 0.566 | 1.706 | 12.238 | 3.815 | 9.630 | 1.166 |
| EDF | 随机 64 点 P95（µs） | 2.11 | 9.92 | 5.42 | — | 5.62 | 3.55 |
| EDF | 完整随机读取会话 | 0.143 | 0.646 | 0.351 | — | 0.328 | 1.222 |
| EDF | Plus 注释 | 0.127 | 0.526 | 0.352 | 2.639 | 0.202 | 0.279 |
| EDF | 写入并关闭 | 0.796 | 1.000 | 5.397 | 5.612 | 1.402 | 1.184 |
| BDF | 打开并关闭 | 0.039 | 7.462 | 0.067 | 1.196 | 0.061 | 0.189 |
| BDF | 前 10 秒 | 0.111 | 7.913 | 1.282 | 1.620 | 1.200 | 0.281 |
| BDF | 全量读取 | 0.902 | 9.801 | 14.229 | 3.448 | 13.647 | 1.388 |
| BDF | 随机 64 点 P95（µs） | 3.28 | 6.13 | 6.90 | — | 6.30 | 4.37 |
| BDF | 完整随机读取会话 | 0.175 | 7.254 | 0.447 | — | 0.414 | 2.683 |
| BDF | Plus 注释 | 0.150 | 7.372 | 0.458 | 4.208 | 0.271 | 0.324 |
| BDF | 写入并关闭 | 1.007 | 2.580 | 6.018 | 7.796 | 1.954 | 1.347 |

</details>

[复现步骤与计时方法](benchmarks/comparison/README.md) · [原始观测与库版本](docs/results/2026-12-09/quantization/comparison.json) · [混合采样率、公开数据集与原生 C++ 基准](docs/benchmark-2026-12-08.md)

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

- [Python API 与示例](docs/python-usage.zh-CN.md) · [C++ 使用指南](docs/cpp-usage.md) · [生成和下载 C++ API 文档](CONTRIBUTING.md#c-api-reference)
- [跨库互操作与功能对照](docs/library-comparison.md) · [EDFlib 接口覆盖](docs/edflib-1.27.md)
- [读取与翻页](docs/reader-performance.md) · [写入与批大小](docs/writer-performance.md)
- [参与开发与运行测试（英文）](CONTRIBUTING.md) · [许可证](LICENSE)
