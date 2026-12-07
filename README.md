# fastbdf

中文 · [English](README.en.md)

[![互操作测试](https://github.com/miyanyan/fastbdf/actions/workflows/interop.yml/badge.svg?branch=main)](https://github.com/miyanyan/fastbdf/actions/workflows/interop.yml)

fastbdf 是一个 C++20 header-only 库，用于读写 EDF/BDF 生理信号和 EDF+/BDF+ 事件。可以按通道样本下标随机读取，也可以一次请求多个采样率不同的通道，各自保留原始采样点和物理单位。C++ 和 Python 均支持读写，Python 接口使用 NumPy 数组。[Apache-2.0 许可证](LICENSE)

## C++ 安装

需要 C++20 编译器，标准库须支持 chrono 时区和格式化。库没有第三方运行时依赖，可直接将 `include/` 加入头文件搜索路径。如果使用 CMake 3.25 或更高版本，有两种接入方式。

**随应用源码构建** · 将 fastbdf 放在 `external/fastbdf`，再链接应用目标。

```cmake
add_subdirectory(external/fastbdf)
target_link_libraries(my_application PRIVATE fastbdf::fastbdf)
```

**使用已安装的包** · 在 fastbdf 源码目录执行以下命令，安装头文件和 CMake 包配置。

```sh
cmake -S . -B build/package -DCMAKE_INSTALL_PREFIX=build/install
cmake --install build/package
```

配置应用时，将 `CMAKE_PREFIX_PATH` 设为 `build/install` 的绝对路径，再链接同一个目标。

```cmake
find_package(fastbdf CONFIG REQUIRED)
target_link_libraries(my_application PRIVATE fastbdf::fastbdf)
```

## 示例：一条记录，两种采样率

下面的程序创建并覆盖当前目录的 `example.bdf`。一条记录长 1 秒，先写 Fp1 的 4 个数字码，再写 Temp 的 1 个数字码。按时间窗读回物理值时，两行的长度分别是 4 和 1。

```cpp
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>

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
    auto rows = reader.read_physical(ids, {0s, 1s});
    return rows[0].size() == 4 && rows[1].size() == 1 ? 0 : 1;
}
```

## Python / NumPy

在源码目录运行 `python -m pip install .`，需要 Python 3.10+ 和 C++20 编译器。下面用 Python 一次写入两个通道各自的整段数组，再回读样本和事件。物理值保留文件头标明的单位，事件时间以纳秒表示。

```python
import fastbdf
import numpy as np

signals = [fastbdf.Signal("Fp1", 4, unit="uV"), fastbdf.Signal("Temp", 1, unit="C")]
info = fastbdf.RecordingInfo(signals, format=fastbdf.Format.bdf_plus)
fp1_codes = np.array([-200, 0, 200, 400, 300, 100, 0, -100], dtype=np.int32)
temp_codes = np.array([20, 21], dtype=np.int16)
with fastbdf.Writer("python-example.bdf", info) as writer:
    writer.write_signals([fp1_codes, temp_codes])
    writer.add_annotation(250_000_000, "stimulus")

with fastbdf.Reader("python-example.bdf") as reader:
    fp1, temp = reader.read_physical_window(["Fp1", "Temp"], start_s=0, stop_s=1)
    codes = reader.read_digital("Fp1", count=4)
    np.testing.assert_array_equal(codes, [-200, 0, 200, 400])
    assert (len(fp1), len(temp)) == (4, 1)
    assert reader.annotations == [(250_000_000, None, b"stimulus")]
```

`write_signals([fp1_codes, temp_codes])` 按文件通道顺序接收一维、C 连续且对齐的 NumPy 数组。示例中每条记录需要 4 个 Fp1 样本和 1 个 Temp 样本，因此 8 点和 2 点正好组成两条记录。每个通道可以独立使用 `int16`、`int32` 数字码或 `float32`、`float64` 物理值。写入前会检查所有通道；存在残缺记录或各通道记录数不一致时，本批次不会写入。可在完整记录边界重复调用。

**写入浮点物理值。** 假设设备量程为 ±100 µV，传入的浮点数组也以 µV 为单位。请显式设置 `physical_range`，默认范围为 `(-1, 1)`，范围外的值会被截到端点。下面按一个 EDF 数字码对应的物理步长校验回读值。

```python
import fastbdf
import numpy as np

samples_uv = np.array([-50.0, -12.5, 0.0, 37.5], dtype=np.float64)
signal = fastbdf.Signal("EEG", 4, unit="uV", physical_range=(-100, 100))
info = fastbdf.RecordingInfo([signal], format=fastbdf.Format.edf_plus)
with fastbdf.Writer("physical.edf", info) as writer:
    writer.write_record(samples_uv)

with fastbdf.Reader("physical.edf") as reader:
    result_uv = reader.read_physical("EEG")
    np.testing.assert_allclose(result_uv, samples_uv, rtol=0, atol=200 / 65535)
```

`reader.read_physical("Fp1")` 直接返回整路波形（文件单位，`float64`）。`reader.read_digital("Fp1", start=1, count=2)` 返回从样本下标 1 开始的两个原始数字码（`int32`）。通道也可以用索引指定。省略 `count` 会读到通道末尾；跨过末尾的请求只返回剩余样本，起点恰在末尾返回空数组，超出末尾则报错。关闭 Reader 后仍可使用返回的数组。

按时间选多路数字码可用 `reader.read_digital_window(["Fp1", "Temp"], start_s=0, stop_s=1)`，每路保留原生采样点。预分配的 `int32` 矩阵可传给 `read_digital_window_into`，通道选择和时间参数与物理值窗口相同。`reader.record_start_ns(i)` 给出第 `i` 条记录相对首条记录的纳秒起点，包含采集中断的时间。通道的传感器和预滤波描述分别见 `signal.transducer` 和 `signal.prefilter`。

`read_physical_window` 和 `read_physical_window_into` 均可按索引（`channels=[0]`）或唯一名称（`labels=["EEG"]`）选择通道。两种选择都接受 `start_s`、`stop_s`（秒，四舍五入到纳秒）或 `start_ns`、`stop_ns`（整数纳秒），起点包含、终点排除。原有的索引位置参数仍以纳秒计。

`header = reader.header` 返回只读文件头快照，关闭 Reader 后仍可使用。`header.start` 是无时区的本地 `datetime`，精确到微秒，`header.subsecond_ns` 保留起始时刻完整的秒内纳秒数。可通过 `format`、`record_duration_ns`、`record_count` 和 `discontinuous` 查看记录布局，通过 `patient`、`recording` 读取原始标识文本，Plus 文件还提供 `patient_name`、`technician` 等结构化字段。

`Writer` 会创建或覆盖指定路径。正常退出 `with` 时自动调用 `finish()` 写回记录数和事件。若代码块抛出异常，文件会关闭，可能只包含部分数据。`write_record` 接受按通道依次拼接的一维数组；各通道每条记录的样本数相同时，也可传入形状为 `(通道数, 每通道样本数)` 的二维数组。输入须按 C 顺序连续且对齐。`int16`、`int32` 表示数字码，`float32`、`float64` 表示文件单位下的物理值。逐通道写入可按文件顺序调用 `write_samples(samples)`，每次提交该通道在当前记录中的全部样本。

`read_physical("EEG", dtype=np.float32)` 和 `read_physical_window(..., dtype=np.float32)` 在双精度标定后直接输出单精度样本。EDF 和 BDF 都支持，默认精度为 `float64`。

`read_digital_into` 接受可写、对齐且连续的 `int32` 数组。`read_physical_into` 和 `read_physical_window_into` 按目标数组的 `float32` 或 `float64` 类型输出。等长通道可以用 `read_physical_window_into` 填充「通道 × 样本」矩阵；混合采样率窗口返回按请求顺序排列的一维数组。名称须唯一，重名时按索引读取。

用 `enumerate(reader.signals)` 可以按文件顺序查看波形通道的 ID 和属性。跨多条记录读取少数通道时，按 ID 升序请求物理相邻的通道，可以减少 I/O 调用。返回的行始终按传入顺序排列。

### 按 Hz 建通道，用秒和字符串读写事件

当采样率已知时，可用关键字 `sample_rate_hz` 替代每记录样本数。这里每条记录长 0.5 秒，EEG 每条有 128 个样本，温度每条有 1 个。

```python
import fastbdf
import numpy as np

signals = [
    fastbdf.Signal("EEG", sample_rate_hz=256, unit="uV"),
    fastbdf.Signal("Temp", sample_rate_hz=2, unit="C"),
]
info = fastbdf.RecordingInfo(signals, format=fastbdf.Format.edf_plus, record_duration_ns=500_000_000)
with fastbdf.Writer("events.edf", info) as writer:
    writer.write_samples(np.zeros(128, dtype=np.int32))
    writer.write_samples(np.array([20], dtype=np.int16))
    writer.add_event(0.125, "刺激开始", duration_s=0.25)

with fastbdf.Reader("events.edf") as reader:
    event, = reader.events
    assert (event.onset_s, event.duration_s, event.text) == (0.125, 0.25, "刺激开始")
```

`RecordingInfo` 用实际记录时长换算样本数，各通道结果须为正整数。比如 2.5 Hz 可以配 2 秒记录，每条恰好 5 点。`add_event()` 接受相对录制起点的秒数，写入时取最近的纳秒；省略 `duration_s` 表示时长未知，`duration_s=0` 表示零时长。`reader.events` 严格按 UTF-8 解码，遇到无效字节会抛出 `UnicodeDecodeError`。需要原始字节或精确整数纳秒时，使用原有的 `reader.annotations` 和 `writer.add_annotation()`。

EDF+ 和 BDF+ 默认在每条记录中为每个注释通道预留 120 字节，包含事件正文、时间信息和分隔符。写长注释时可以调大容量，例如 `fastbdf.Writer(path, info, annotation_bytes_per_signal=240)`。事件放不下时，`finish()` 或正常退出 `with` 会报错。

## 格式和边界

| 场景 | 行为 |
|---|---|
| 文件格式 | 读写经典 EDF（16 位）、BDF（24 位）及连续 EDF+/BDF+。可读有正记录时长的不连续波形，时间窗跳过间断。Writer 写连续记录。零时长记录仅支持纯注释文件。 |
| 读取 | 窗口为左闭右开。数字码和标定后的物理值分别读取；C++ 的 `sample_time` 保留不足 1 ns 的分数部分。无共享游标的 `read_at` 可并发读取，每个 Cursor 分别维护位置。 |
| 注释 | C++ 默认延迟加载，Python 默认在打开时加载。支持负增益、亚秒起点、多个注释通道。缺失时长有别于零时长。头字段使用可打印 ASCII，事件正文由调用方提供 UTF-8 字节。 |
| 写入 | 每个 Writer 由一个线程操作。可按通道写一条记录的样本，也可按文件通道顺序写整条记录。整数是数字码，浮点是物理值。预编码小端波形可用 `write_packed_records` 一次提交多条完整记录，库插入注释通道。 |
| 完成与错误 | 显式调用 `finish()` 校验记录并写回事件和记录数。`flush()` 将已完成记录交给底层流；两者均不承诺断电持久化。C++ 异常为 `fastbdf::Error`。 |

[完整 C++ 用法与格式细节](docs/cpp-usage.md) · [安装后可编译的最小示例](tests/consumer/roundtrip.cpp)

## 性能实测

在 Windows 11、Ryzen 7 9700X、文件缓存已预热的条件下，用 Python 打开 BioSemi BDF 并读取全部 65 个通道的物理值，耗时中位数为 fastbdf 35.61 ms、edfio 172.52 ms、pyEDFlib 964.89 ms。在已打开的合成 BDF+ 上随机读取 64 个数字样本，三者的 P95 分别为 9.6 µs、7.2 µs、14.7 µs。报告中列出了输入文件、单位、计时范围和原始数据。[读取基准报告](docs/benchmark-2026-12-02.md)

## 项目文档

| 主题 | 文档 |
|---|---|
| C++ API | [混合采样率窗口、游标、注释与写入](docs/cpp-usage.md) |
| 互操作 | [库功能对比](docs/library-comparison.md) · [EDFlib 1.27 接口覆盖](docs/edflib-1.27.md) |
| 性能 | [读取与翻页](docs/reader-performance.md) · [写入与批大小](docs/writer-performance.md) · [Python 与 MNE](docs/python-benchmark.md) |
| 参与开发 | [构建、测试与提交检查（英文）](CONTRIBUTING.md) |
