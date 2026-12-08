# fastbdf

[English](README.md) · **简体中文**

[![Interoperability tests](https://github.com/miyanyan/fastbdf/actions/workflows/interop.yml/badge.svg?branch=main)](https://github.com/miyanyan/fastbdf/actions/workflows/interop.yml) · [Apache-2.0 许可证](LICENSE)

用 C++20 或 Python 读写 EDF、BDF 生理信号文件。一次按时间窗读取，就能同时取得 256 Hz 的脑电和 1 Hz 的温度，各通道保留原始采样点和物理单位。C++ 库只需头文件，Python 接口返回 NumPy 数组。

## 性能对比

在 Windows 11、Ryzen 7 9700X 的热缓存测试中，共比较了 24 组文件和工作负载。默认读取在首轮有 **22 组**快于 edfio 和 pyEDFlib，第二轮为 **21 组**。显式传入 `mapped=True` 时，两轮均在 **全部 24 组**中领先。下表为第一轮结果。打开关闭、前 10 秒和全量读取取 9 次中位数，随机短读取 240 次请求的 P95。耗时越低越好。

| Python 工作负载 | fastbdf（默认） | fastbdf（`mapped=True`） | edfio | pyEDFlib |
| --- | ---: | ---: | ---: | ---: |
| 合成 BDF+C · 打开并关闭（ms） | 0.271 | **0.169** | 5.245 | 0.745 |
| 合成 BDF · 随机 64 点 P95（µs） | 12.31 | **2.51** | 6.70 | 17.10 |
| 合成 BDF+C · 随机 64 点 P95（µs） | 12.30 | **1.90** | 6.90 | 16.60 |
| Sleep-EDF · 随机 64 点 P95（µs） | 17.50 | **5.00** | 19.41 | 31.91 |
| Sleep-EDF · 全部 7 通道全量（ms） | **33.74** | 43.24 | 63.28 | 863.88 |
| BioSemi · 全部 65 通道前 10 秒（ms） | **1.43** | 1.84 | 134.14 | 31.76 |
| BioSemi · 全部 65 通道全量（ms） | **25.01** | 37.24 | 175.21 | 1,017.72 |

| 其他工作负载 | 对照库 | fastbdf 默认（ms） | 对照库（ms） |
| --- | --- | ---: | ---: |
| C++ · 16 通道 BDF+ 全窗数字码 | EDFlib 1.27 | **16.36** | 732.94 |
| C++ · 写入并完成 BDF+ 波形 | EDFlib 1.27 | **27.49** | 80.38 |
| C++ · BDF+ 的 16 个通道，读取物理值并换算为伏特 | MNE-Python 1.13.2 | **9.09** | 26.35 |
| Python · BioSemi 的 64 个 EEG 通道，换算为伏特 | MNE-Python 1.13.2 | **30.17** | 91.11 |

运行 `pixi run --locked -e mne benchmark` 可执行整套跨库对比。[环境配置与数据集](CONTRIBUTING.md#benchmarks) · [完整结果与原始数据](docs/benchmark-2026-12-08.md)

## 安装

**Python 3.10+** · 在源码目录执行以下命令，需要 C++20 编译器。

```sh
python -m pip install .
```

**C++20** · 将 `include/` 加入头文件搜索路径，或把 fastbdf 放到 `external/fastbdf` 后链接 CMake 目标。标准库需支持 C++20 chrono 格式化，CMake 接入需要 3.25 或更高版本。

```cmake
add_subdirectory(external/fastbdf)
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

当各通道在窗口内的样本数相同，可向 `read_physical_into` 直接传入 `fastbdf::MatrixView<double>::row_major(buffer, channels, samples)`。按采样点交错存储时用 `column_major`，有填充或需要写入子矩阵时用 `strided(buffer, channels, samples, channel_stride, sample_stride)`。两个步长均以元素为单位。各通道样本数不同时使用逐通道输出。

在 C++ 中，第三个构造参数默认为 `fastbdf::FileAccess::positional`。要映射已录完的文件，使用 `fastbdf::Reader reader(path, fastbdf::AnnotationMode::lazy, fastbdf::FileAccess::mapped);`。写入时调用 `finish()` 回填记录数和事件。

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
