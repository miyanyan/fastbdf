# <img src="docs/assets/fastbdf.svg" width="60" height="60" alt=""> <img src="docs/assets/fastbdf-wordmark.svg" width="223" height="60" alt="fastbdf">

**用 C++20 和 NumPy 读写 EDF、BDF 生理信号。** 按通道和时间窗读取长记录，保留各通道的采样率、标定信息和事件时间。

[![PyPI](https://img.shields.io/pypi/v/fastbdf?label=PyPI)](https://pypi.org/project/fastbdf/)
[![Python versions](https://img.shields.io/badge/Python-3.10%2B-405fff)](https://pypi.org/project/fastbdf/#files)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-405fff)](docs/cpp-usage.md)
[![Interop CI](https://github.com/miyanyan/fastbdf/actions/workflows/interop.yml/badge.svg?branch=main)](https://github.com/miyanyan/fastbdf/actions/workflows/interop.yml)
[![Wheels](https://github.com/miyanyan/fastbdf/actions/workflows/wheels.yml/badge.svg?event=push)](https://github.com/miyanyan/fastbdf/actions/workflows/wheels.yml)
[![License](https://img.shields.io/badge/license-Apache--2.0-405fff)](LICENSE)

[English](README.md) · **简体中文** · [Python 指南](docs/python-usage.zh-CN.md) · [C++ 指南](docs/cpp-usage.md) · [功能对比](#功能对比) · [基准测试](#基准测试) · [更新日志](CHANGELOG.md)

<p align="center">
  <a href="https://blog.miyan.site/fastbdf/benchmarks/?lang=zh&amp;dataset=biosemi&amp;platform=linux&amp;baseline=BioSig">
    <picture>
      <source media="(prefers-color-scheme: dark)" srcset="docs/assets/benchmark-dark.png">
      <img src="docs/assets/benchmark-light.png" width="860" alt="Linux（WSL2）上全量读取 BioSemi BDF 的耗时中位数及 fastbdf C++ 相对各库的加速比。fastbdf C++ 9.40 ms（1.00×），fastbdf Python 10.28 ms（1.09×），BioSig 52.13 ms（5.55×），MNE 57.69 ms（6.14×），EDFlib 107.62 ms（11.45×），edfio 171.27 ms（18.23×），pyEDFlib 551.26 ms（58.66×）。">
    </picture>
  </a>
  <br>
  <em>7 个接口均以默认设置读取同一份 65 通道文件。加速比为各行耗时中位数除以 fastbdf C++ 的耗时中位数。</em>
  <br>
  <a href="https://blog.miyan.site/fastbdf/benchmarks/?lang=zh&amp;dataset=biosemi&amp;platform=linux&amp;baseline=BioSig"><strong>切换平台，查看各库实测结果 ↗</strong></a> · <a href="#写入对比">查看写入对比 ↓</a>
</p>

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

从现有文件中读取两个通道的前 10 秒。将文件名和通道名换成实际值。

```python
import fastbdf

with fastbdf.Reader("recording.bdf") as reader:
    fp1, fp2 = reader.read_physical(
        ["Fp1", "Fp2"], fastbdf.TimeRange(0, 10), as_list=True
    )
```

单通道数组或每行一个通道的同采样率矩阵可以一次写完。输入须按 `Writer` 的默认设置组成完整记录。以下示例创建或覆盖 EDF+ 文件 `pair.edf`。

```python
import fastbdf
import numpy as np

data = np.array([[0.5, 1.0, -0.5, 0.0], [1.0, 2.0, 3.0, 4.0]])
fastbdf.write("pair.edf", data, sample_rate_hz=4, labels=["Fp1", "Fp2"], unit="uV", events=[(0.25, "start")])
```

<details>
<summary>C++ · 用 fastbdf::write() 写入相同的数据</summary>

```cpp
#include <chrono>

#include <fastbdf/writer.hpp>

int main()
{
    using namespace std::chrono_literals;
    const double data[][4] = {{0.5, 1.0, -0.5, 0.0}, {1.0, 2.0, 3.0, 4.0}};
    fastbdf::write("pair.edf", data, 4,
                   {.labels = {"Fp1", "Fp2"}, .unit = "uV", .events = {{250ms, {}, "start"}}});
}
```

</details>

需要自定义记录时长、增加注释容量、混合采样率或流式写入时，使用 `Writer`。下面两个示例都会在当前目录创建或覆盖 `example.bdf`，写入两种采样率的波形和一条文本事件。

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
    writer.write_digital(
        [np.array([-200, 0, 200, 400], np.int32), np.array([20], np.int16)]
    )
    writer.add_event(0.25, "stimulus")

with fastbdf.Reader("example.bdf") as reader:
    eeg, temp = reader.read_physical(["EEG", "Temp"], fastbdf.TimeRange(0, 1), as_list=True)
    event = reader.events[0]
    print(f"{eeg.size} EEG samples, {temp.size} temperature sample, {event.text}")
    assert (eeg.size, temp.size) == (4, 1)
    assert event.text == "stimulus"
```

`read_digital` 默认返回 `int32` 数字码，EDF 和 EDF+ 还支持 `dtype=np.int16`。`read_physical` 返回标定后的物理值。安装包自带类型提示，支持 IDE 补全、mypy 和 Pyright。例如，`read_physical("EEG", dtype=np.float32)` 的返回类型会推断为 `NDArray[np.float32]`。

关键字参数 `mapped` 决定本次打开文件后的读取方式。

| Python 调用 | 文件访问方式 |
| --- | --- |
| `Reader(path)` 或 `Reader(path, mapped=False)` | 每次都按文件偏移读取，连续短读也使用同一方式。 |
| `Reader(path, mapped=True)` | 在打开时建立只读内存映射，适合反复读取已录完文件中的短片段。请在 Reader 关闭前保持文件内容和长度不变。 |

[Python 与 NumPy 指南](docs/python-usage.zh-CN.md)

</details>

<details>
<summary>C++ · 创建并读回 BDF+ 文件</summary>

各通道只需指定采样率（Hz）。写入器自动选择兼容的最短整数秒时长。如需更短的记录，可显式设置 `info.record_duration`。创建后可通过 `writer.info().record_duration` 和 `writer.info().signals[i].samples_per_record` 查看实际时长与每通道样本数。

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
    info.add_signal({.label = "Fp1", .unit = "uV", .sample_rate_hz = 4});
    info.add_signal({.label = "Temp", .unit = "C", .sample_rate_hz = 1});

    auto writer = fastbdf::Writer::create("example.bdf", info);
    writer.write_digital_record(std::array<std::int32_t, 5>{-200, 0, 200, 400, 20});
    writer.add_annotation({250ms, std::nullopt, "stimulus"});
    writer.close();

    fastbdf::Reader reader("example.bdf");
    const auto channels = reader.select({"Fp1", "Temp"});
    std::vector<std::vector<double>> rows;
    reader.read_physical(channels, {0s, 1s}, rows);
    return rows[0].size() == 4 && rows[1].size() == 1 ? 0 : 1;
}
```

C++ 的 `read_physical` 将标定后的物理值写入 `float` 或 `double` 缓冲区，单位见 `reader.signals()[id].unit`。`read_digital` 将数字码写入 `std::int32_t` 缓冲区。EDF 和 EDF+ 还支持 `std::int16_t` 数字输出。BDF 和 BDF+ 的 24 位数字码须用 `std::int32_t` 接收。单通道传入索引，多通道传入索引序列。vector 会自动调整大小。复用固定存储时，可以传入互不重叠的 span，每行长度须为 `reader.sample_count(channel, window)`。

当各通道采样率相同，可向 `read_physical` 直接传入 `fastbdf::MatrixView<double>::row_major(buffer, channels, samples)`。按采样点交错存储时用 `column_major`，有填充或需要写入子矩阵时用 `strided(buffer, channels, samples, fastbdf::MatrixStrides{.channel = row_pitch, .sample = 1})`。两个步长均以元素为单位。混合采样率使用逐通道输出。

在 C++ 中，`ReaderOptions::access` 默认为 `fastbdf::FileAccess::positional`。要映射已录完的文件，使用 `fastbdf::Reader reader(path, {.access = fastbdf::FileAccess::mapped});`。

录制中调用 `writer.flush()`，成功后即可读到完整记录和已添加的事件。若空间不足，Writer 会报错并保留尚未写入的事件。显式调用 `close()` 可以回填记录数并捕获收尾错误。C++ Writer 析构时也会尝试关闭文件，包括因异常退出作用域时。

</details>

## 功能对比

[测试文件](tests/python_interop.py)中有 32 Hz 和 14 Hz 两个通道。取同一秒的波形时，fastbdf 一次调用就能填满两个数组，分别保留 **32 个和 14 个样本**。

| 库 | 混合采样率时间窗 | 读取样本 | 写入与编辑 |
|---|---|---|---|
| **fastbdf** · C++20 / Python | 一次指定时间窗，每个通道返回一行 | 读取数字码或文件原单位的物理值，可复用输出缓冲区 | 整文件写入，或边采集边写记录和事件。`flush()` 成功后，完整记录和事件即可读。 |
| [edfio 0.4.18](https://edfio.readthedocs.io/en/stable/) | 逐通道按秒切片 | [数字码或物理值的 NumPy 切片](https://edfio.readthedocs.io/en/stable/generated/edfio.EdfSignal.html) | 修改头部、删除通道、匿名化，再写出 EDF 或 BDF。 |
| [pyEDFlib 0.1.42](https://pyedflib.readthedocs.io/en/latest/ref/edfreader.html) | 逐通道指定起始样本和样本数 | `readSignal` 返回数组，`readsignal` 和 `read_digital_signal` 可写入已有数组 | [写出经典格式和 Plus 格式](https://pyedflib.readthedocs.io/en/latest/ref/edfwriter.html)，Plus 文件可写注释。 |
| [MNE-Python 1.13.2](https://mne.tools/stable/generated/mne.io.read_raw_edf.html) | 同一个 `Raw` 会把本例的 14 Hz 通道上采样到 32 Hz | `get_data()` 返回物理值，[EEG 默认单位为 V](https://mne.tools/stable/documentation/implementation.html) | 滤波、按事件分段，或[通过 edfio 导出 EDF](https://mne.tools/stable/generated/mne.export.export_raw.html)。 |
| [EDFlib 1.27](https://gitlab.com/Teuniz/EDFlib/-/blob/v1.27/edflib.h) · C | 逐通道按样本定位和读取 | 将数字码或物理值读入调用方缓冲区 | 按通道或整条记录写入 EDF+、BDF+。 |
| [BioSig 3.0.2](https://biosig.sourceforge.net/) · C | `sread` 将各通道放到[共同采样网格](tests/biosig.cpp)上 | 可选择标定前或标定后的值 | 用 `swrite` [按记录写入 EDF 或 BDF](benchmarks/comparison/peers.c)。 |

读取 **EDF+D** 时，fastbdf 按实际时间定位，跳过采集中断，只返回录到的样本。[edfio 将 EDF+D 视为连续记录](https://edfio.readthedocs.io/en/stable/#known-limitations)。另见[各库调用示例](docs/library-comparison.md#按名称提取混合采样率的片段)、[格式支持](#格式支持)和[跨库互操作](#跨库互操作)。

## 基准测试

**交互式图表** · [Linux（WSL2）](https://blog.miyan.site/fastbdf/benchmarks/?lang=zh&platform=linux) · [Windows 11](https://blog.miyan.site/fastbdf/benchmarks/?lang=zh&platform=windows)

**真实文件** · [Sleep-EDF](https://blog.miyan.site/fastbdf/benchmarks/?lang=zh&dataset=sleep-edf) 包含 22 小时 5 分钟的混合采样率信号，[BioSemi](https://blog.miyan.site/fastbdf/benchmarks/?lang=zh&dataset=biosemi) 包含 5 分 28 秒的 65 通道信号。每项全量读取测量 9 次。主图选取两个平台、两份文件中，fastbdf 默认读取相对最快第三方库领先最多的一项。BioSig 仅在 Linux 上参与测试。Windows 11 上读取同一份 BioSemi 文件，fastbdf C++ 用时 17.45 ms，fastbdf Python 用时 18.29 ms，最快的第三方库 MNE 用时 94.30 ms。

**Python 复用缓冲区** · 通道采样率不同时，可以给每个通道准备一个数组，调用一次 `reader.read_physical(out=rows)`。在[单独的 Sleep-EDF 测试](benchmarks/comparison/README.md#reusing-python-buffers-at-different-sample-rates)中，v0.0.2 需要按采样率分两次读取全部 7 个通道。改为一次读取后，Windows 11 上的耗时中位数从 35.12 ms 降至 **18.00 ms**，Linux（WSL2）上从 12.84 ms 降至 11.94 ms。

### 写入对比

7 个接口把同一组 10 分钟的合成信号分别写成 EDF 和 BDF。C++ 和 Python 映射同一份输入文件，在计时前准备好 fastbdf 的通道和记录视图。两列使用相同的时间刻度，加速比按各接口耗时除以同格式的 fastbdf C++ 耗时计算。

<p align="center">
  <a href="https://blog.miyan.site/fastbdf/benchmarks/?lang=zh&amp;platform=linux&amp;op=write">
    <picture>
      <source media="(prefers-color-scheme: dark)" srcset="docs/assets/benchmark-writers-dark.png">
      <img src="docs/assets/benchmark-writers-light.png" width="860" alt="Linux（WSL2）上 7 个写入接口的耗时中位数和加速比。写入 10 分钟 EDF，fastbdf C++ 用时 23.46 ms，Python 用时 23.77 ms。写入 BDF 分别用时 26.74 ms 和 27.40 ms。">
    </picture>
  </a>
</p>

在 Linux（WSL2）上用 Ryzen 7 9700X 和热缓存测量 7 次，取中位数。查看 15 秒到 10 分钟的写入曲线和参数对比 · [EDF](https://blog.miyan.site/fastbdf/benchmarks/?lang=zh&platform=linux&op=write&format=edf) · [BDF](https://blog.miyan.site/fastbdf/benchmarks/?lang=zh&platform=linux&op=write)

<details>
<summary>10 分钟合成文件的读写耗时（毫秒）</summary>

| 格式 | 操作 | fastbdf C++ | fastbdf Python | EDFlib |
| --- | --- | ---: | ---: | ---: |
| BDF | 全量读取 | 8.60 | 9.23 | 108.17 |
| BDF | 写入 | 26.74 | 27.40 | 59.55 |
| EDF | 全量读取 | 6.68 | 7.11 | 86.14 |
| EDF | 写入 | 23.46 | 23.77 | 44.03 |

</details>

整文件读写包含打开、编解码和关闭。每个用例在预热前分配好调用方缓冲区，预热和正式测量共用同一块内存。库内部分配仍计时。交互图可切换内存映射、float32 和写入策略。误差线覆盖第 25 至 75 百分位。

[测试方法与复现](benchmarks/comparison/README.md) · [Linux 测试结果](docs/results/linux/table-zh.md) · [Windows 测试结果](docs/results/windows/table-zh.md)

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
