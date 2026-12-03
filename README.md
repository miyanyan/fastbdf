# fastbdf

中文 · [English](README.en.md)

fastbdf 是一个 C++20 header-only 库，用于读写 EDF/BDF 生理信号和 EDF+/BDF+ 事件。可以按通道样本下标随机读取，也可以一次请求多个采样率不同的通道，各自保留原始采样点和物理单位。C++ 和 Python 均支持读写，Python 接口使用 NumPy 数组。[Apache-2.0 许可证](LICENSE)

## C++ 接入

将 `include/` 加入头文件搜索路径并启用 C++20 即可，无第三方运行时依赖。使用 CMake 时，可以用 `add_subdirectory` 引入项目，或从源码根目录安装：

```sh
cmake -S . -B build/package -DCMAKE_INSTALL_PREFIX=build/install
cmake --install build/package
```

让应用的 `CMAKE_PREFIX_PATH` 指向安装目录的绝对路径，然后链接：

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

在源码目录运行 `python -m pip install .`，需要 Python 3.10+ 和 C++20 编译器。下面用 Python 写入一条混合采样率记录，再回读样本和事件。物理值保留文件头标明的单位，事件时间以纳秒表示。

```python
import fastbdf
import numpy as np

signals = [fastbdf.Signal("Fp1", 4, unit="uV"), fastbdf.Signal("Temp", 1, unit="C")]
info = fastbdf.RecordingInfo(signals, format=fastbdf.Format.bdf_plus)
with fastbdf.Writer("python-example.bdf", info) as writer:
    writer.write_record(np.array([-200, 0, 200, 400, 20], dtype=np.int32))
    writer.add_annotation(250_000_000, "stimulus")

with fastbdf.Reader("python-example.bdf") as reader:
    fp1, temp = reader.read_physical_window(["Fp1", "Temp"], start_s=0, stop_s=1)
    codes = np.empty(4, dtype=np.int32)
    n = reader.read_digital_into(0, 0, codes)
    assert (len(fp1), len(temp), n) == (4, 1, 4)
    assert reader.annotations == [(250_000_000, None, b"stimulus")]
```

`Writer` 会创建或覆盖指定路径。正常退出 `with` 时自动调用 `finish()` 写回记录数和事件。若代码块抛出异常，文件会关闭，可能只包含部分数据。`write_record` 接受按通道依次拼接的一维数组；各通道每条记录的样本数相同时，也可传入形状为 `(通道数, 每通道样本数)` 的二维数组。输入须按 C 顺序连续且对齐。`int16`、`int32` 表示数字码，`float32`、`float64` 表示文件单位下的物理值。逐通道写入可按文件顺序调用 `write_samples(samples)`，每次提交该通道在当前记录中的全部样本。

`read_digital_into` 和 `read_physical_into` 将结果写入可写、对齐且连续的 `int32` 或 `float64` 数组。等长通道可以用 `read_physical_window_into` 填充「通道 × 样本」矩阵；混合采样率窗口返回按请求顺序排列的一维数组。名称须唯一，重名时按索引读取。

用 `enumerate(reader.signals)` 可以按文件顺序查看波形通道的 ID 和属性。跨多条记录读取少数通道时，按 ID 升序请求物理相邻的通道，可以减少 I/O 调用。返回的行始终按传入顺序排列。

## 格式和边界

| 场景 | 行为 |
|---|---|
| 文件格式 | 读写经典 EDF（16 位）、BDF（24 位）及连续 EDF+/BDF+。可读有正记录时长的不连续波形，时间窗跳过间断。Writer 写连续记录。零时长记录仅支持纯注释文件。 |
| 读取 | 窗口为左闭右开。数字码和标定后的物理值分别读取；C++ 的 `sample_time` 保留不足 1 ns 的分数部分。无共享游标的 `read_at` 可并发读取，每个 Cursor 分别维护位置。 |
| 注释 | C++ 默认延迟加载，Python 默认在打开时加载。支持负增益、亚秒起点、多个注释通道。缺失时长有别于零时长。头字段使用可打印 ASCII，事件正文由调用方提供 UTF-8 字节。 |
| 写入 | 每个 Writer 由一个线程操作。可按通道写一条记录的样本，也可按文件通道顺序写整条记录。整数是数字码，浮点是物理值。预编码小端波形可用 `write_packed_records` 一次提交多条完整记录，库插入注释通道。 |
| 完成与错误 | 显式调用 `finish()` 校验记录并写回事件和记录数。`flush()` 将已完成记录交给底层流；两者均不承诺断电持久化。C++ 异常为 `fastbdf::Error`。 |

[完整 C++ 用法与格式细节](docs/cpp-usage.md) · [安装后可编译的最小示例](tests/consumer/roundtrip.cpp)

## 与其他库的实测

2026-12-02 在 Windows 11、Ryzen 7 9700X 上测量，使用操作系统文件缓存。表内为耗时中位数，各行只比较同一调用层和工作负载。

| 工作负载 | fastbdf | 同条件对照 |
|---|---:|---|
| Python，真实 BioSemi BDF，打开并读取全部 65 通道的物理值 | 35.61 ms | edfio 172.52 ms，pyEDFlib 964.89 ms |
| Python，合成 BDF+，打开并取出全部 3 条事件、读取各通道前 10 秒 | 0.42 ms | edfio 6.13 ms，pyEDFlib 3.85 ms |
| C++ 原生，已打开的 BDF+，读取全部 16 通道数字码 | 24.40 ms | EDFlib 691.45 ms |

短读的排序取决于是否包含打开成本。edfio 在打开 BDF 时已将波形解码到内存。同一合成 BDF+ 保持打开时，Python 每次随机读取 64 个数字码并分配独立的 int32 数组，240 次请求的 P95 为 fastbdf **9.6 µs**、edfio **7.2 µs**、pyEDFlib **14.7 µs**。Python 首屏和全量数据取 9 次单次调用的中位数；C++ 全通道窗口包含结果分配，单通道扫描复用缓冲区，报告 7 轮平均耗时的中位数。[本轮方法、复算示例及原始数据](docs/benchmark-2026-12-02.md)

需要 EDFlib 的 C ABI 时可直接使用 EDFlib；fastbdf 提供 C++ 对象和多通道窗口。fastbdf、edfio 和 pyEDFlib 均支持 Python 读写。MNE 适合需要 Raw、通道类型和 SI 单位的分析流程。BioSig 的 C 接口也能用于跨格式读取，其混合采样率输出需注意共同采样网格。[功能与互操作对照](docs/library-comparison.md) · [EDFlib 1.27 逐项对照](docs/edflib-1.27.md)

历史实验覆盖[读取与翻页](docs/reader-performance.md)、[写入与 packed 批大小](docs/writer-performance.md)和[MNE 的 Python 读取性能](docs/python-benchmark.md)。历史 MNE 对照仅取 BioSemi 的 64 路 EEG，并统一转换为伏特；本轮三库表保留文件单位，包含第 65 路 Status。本轮对 MNE 只复验了互操作性。

## 开发与验证

原生测试使用 Pixi 和已 bootstrap 的 vcpkg（设置 `VCPKG_ROOT`）。Python 测试使用锁定的 `mne` 环境。可通过 `FASTBDF_INTEROP_FILE` 追加一个本地 EDF/BDF 文件做 EDFlib 逐点核对。

```sh
pixi run --locked test
pixi run --locked -e mne test-binding
pixi run --locked -e mne test-mne
pre-commit run --all-files
```
