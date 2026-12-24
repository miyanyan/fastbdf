# Python 与 NumPy

[English](python-usage.md) · [项目首页](../README.zh-CN.md)

## 一次写入完整数组

```python
import fastbdf
import numpy as np

data = np.arange(32, dtype=np.int32).reshape(2, 16)
fastbdf.write("pair.bdf", data, sample_rate_hz=8, labels=["A", "B"],
              events=[(0.25, "start"), (1.0, 0.125, "stimulus")])
with fastbdf.Reader("pair.bdf") as reader:
    np.testing.assert_array_equal(reader.read_digital("B"), data[1])
```

`fastbdf.write(path, data, sample_rate_hz=...)` 创建或覆盖文件，返回前完成收尾。输入为单通道一维数组或形状为 `(通道数, 样本数)` 的矩阵。所有通道共用采样率和可选的 `unit`。省略 `labels` 时依次命名为 `Ch1`、`Ch2` 等。`start` 接受 datetime 或 Unix 纳秒，默认使用当前 UTC 时间。

- `.edf` 和 `.bdf` 分别选择 EDF+ 和 BDF+。显式传入的 `format` 优先。经典 EDF 和 BDF 不支持事件。
- `int16` 和 `int32` 按数字码写入，每个码对应一个单位，超出格式范围时报错。`float32` 和 `float64` 须为有限值，写入时逐通道选择物理量程，并按格式的数字分辨率量化。
- 事件使用秒为单位，接受 `(起点, 文本)` 和 `(起点, 时长, 文本)`，也可以直接传入 `reader.events`。Plus 格式每条记录有一个默认的 120 字节注释通道，包含计时信息。
- 输入须按 `Writer` 的默认记录时长组成完整记录。整数采样率使用一秒记录，2.5 Hz 使用两秒记录，每条五个样本。样本不足整条记录或事件放不下时，调用会在打开文件前报错。

需要自定义记录时长、增加注释容量、流式写入、混合采样率、不同通道单位或固定量程时，使用 `Writer`。例如要以 8 Hz 写入 12 个样本，可以在 `RecordingInfo` 上设置 `record_duration_ns=500_000_000`，写成三条记录，每条四个样本。

## 读取文件与写入混合采样率

`Reader(path)` 默认使用 `fastbdf.AnnotationMode.lazy`。首次访问 `reader.events` 或 `reader.annotations` 时才解析并缓存事件，此时可能报告事件格式错误。需要在打开文件时解析事件，可传入 `annotation_mode=fastbdf.AnnotationMode.all`。

`Reader(path)` 和 `Reader(path, mapped=False)` 始终按文件偏移读取。要启用只读内存映射，使用 `with fastbdf.Reader(path, mapped=True) as reader:`。Reader 在打开文件时建立映射，由操作系统按需载入页面，适合反复读取已录完文件中的短片段。请在 Reader 关闭前保持文件内容和长度不变。若无法建立映射，打开文件时会抛出异常。

如果旧代码传入了 `mapped=None` 来自动选择读取方式，请省略该参数或改传 `mapped=False`。

默认的 `fastbdf.RecordCountPolicy.strict` 要求文件在完整记录边界结束，并校验文件头声明的记录数。声明为 `-1` 表示数量未知，此时按文件长度推算。

使用 `fastbdf.Reader(path, record_count_policy=fastbdf.RecordCountPolicy.infer)` 可按文件长度读取全部完整记录，即使其数量多于或少于声明值。`reader.header.declared_record_count` 保留声明值，`record_count` 是实际可读条数，`ignored_tail_bytes` 是跳过的末尾字节数。例如，文件头声明有 3 条、数据区只有 2 条半时，Reader 会读出前 2 条，并报告第 3 条已写入的字节数。两个策略都只读源文件，使用相同的文件头和注释解析规则。

在源码目录运行 `python -m pip install .`，需要 Python 3.10+ 和 C++20 编译器。下面用 Python 一次写入两个通道各自的整段数组，再回读样本和事件。物理值保留文件头标明的单位，事件时间以纳秒表示。

```python
import fastbdf
import numpy as np

signals = [fastbdf.Signal("Fp1", sample_rate_hz=4, unit="uV"), fastbdf.Signal("Temp", sample_rate_hz=1, unit="C")]
info = fastbdf.RecordingInfo(signals, format=fastbdf.Format.bdf_plus)
fp1_codes = np.array([-200, 0, 200, 400, 300, 100, 0, -100], dtype=np.int32)
temp_codes = np.array([20, 21], dtype=np.int16)
with fastbdf.Writer("python-example.bdf", info) as writer:
    writer.write_digital([fp1_codes, temp_codes])
    writer.add_annotation(250_000_000, "stimulus")

with fastbdf.Reader("python-example.bdf") as reader:
    fp1, temp = reader.read_physical_window(["Fp1", "Temp"], start_s=0, stop_s=1, as_list=True)
    codes = reader.read_digital("Fp1", count=4)
    np.testing.assert_array_equal(codes, [-200, 0, 200, 400])
    assert (len(fp1), len(temp)) == (4, 1)
    assert reader.annotations == [(250_000_000, None, b"stimulus")]
```

`write_digital([fp1_codes, temp_codes])` 按文件通道顺序接收一维、C 连续且对齐的 NumPy 数组。示例中每条记录需要 4 个 Fp1 样本和 1 个 Temp 样本，因此 8 点和 2 点正好组成两条记录。`write_digital` 接受 `int16`、`int32` 数字码，`write_physical` 接受 `float32`、`float64` 物理值。混合写入时使用 `writer.write_mixed([eeg, status])`，按每行的类型分别处理物理值和数字码。写入前会检查所有通道；存在残缺记录或各通道记录数不一致时，本批次不会写入。可在完整记录边界重复调用。一次传入多条记录时，写入器分块编码，返回前将最后一块也交给输出流。需要刷新输出流时可调用 `flush()`。

各通道采样率和 dtype 相同时，可以直接调用 `writer.write_digital(matrix)` 或 `writer.write_physical(matrix)`，传入形状为 `(通道数, 每通道总样本数)`、C 连续且对齐的二维 NumPy 数组。每行按文件顺序对应一个波形通道，可以包含多条完整记录。例如每个通道每条记录有 256 个样本时，形状为 `(64, 512)` 的矩阵可以一次写入两条记录。

**写入浮点物理值。** 假设设备量程为 ±100 µV，传入的浮点数组也以 µV 为单位。请显式设置 `physical_range`，默认范围为 `(-1, 1)`，范围外的值会被截到端点。下面按一个 EDF 数字码对应的物理步长校验回读值。

```python
import fastbdf
import numpy as np

samples_uv = np.array([-50.0, -12.5, 0.0, 37.5], dtype=np.float64)
signal = fastbdf.Signal("EEG", sample_rate_hz=4, unit="uV", physical_range=(-100, 100))
info = fastbdf.RecordingInfo([signal], format=fastbdf.Format.edf_plus)
with fastbdf.Writer("physical.edf", info) as writer:
    writer.write_physical_record(samples_uv)

with fastbdf.Reader("physical.edf") as reader:
    result_uv = reader.read_physical("EEG")
    np.testing.assert_allclose(result_uv, samples_uv, rtol=0, atol=200 / 65535)
```

`reader.read_physical("Fp1")` 直接返回整路波形（文件单位，`float64`）。`reader.read_digital("Fp1", start=1, count=2)` 返回从样本下标 1 开始的两个原始数字码（`int32`）。通道也可以用索引指定。省略 `count` 会读到通道末尾；跨过末尾的请求只返回剩余样本，起点恰在末尾返回空数组，超出末尾则报错。关闭 Reader 后仍可使用返回的数组。

`read_physical_window` 和 `read_digital_window` 默认按通道请求顺序返回可写、C 连续的 NumPy 矩阵，形状为 `(通道数, 样本数)`。单通道返回 `(1, 样本数)`，空选择返回 `(0, 0)`。选中的通道须具有相同采样率。传入 `as_list=True` 可按各通道原生采样率返回独立的一维数组列表。需要复用矩阵时传入 `out=matrix`，调用会填充并返回同一个数组。输出精度取自该数组的 dtype；读取物理值时若显式指定 `dtype`，两者须一致。

按时间选多路数字码可用 `reader.read_digital_window(["Fp1", "Temp"], start_s=0, stop_s=1, as_list=True)`，每路保留原生采样点。预分配的 `int32` 矩阵可传给 `read_digital_window_into`，通道选择和时间参数与物理值窗口相同。`reader.record_start_ns(i)` 给出第 `i` 条记录相对首条记录的纳秒起点，包含采集中断的时间。通道的传感器和预滤波描述分别见 `signal.transducer` 和 `signal.prefilter`。

`read_physical_window` 和 `read_physical_window_into` 均可按索引（`channels=[0]`）或唯一名称（`labels=["EEG"]`）选择通道。两种选择都接受 `start_s`、`stop_s`（秒，四舍五入到纳秒）或 `start_ns`、`stop_ns`（整数纳秒），起点包含、终点排除。原有的索引位置参数仍以纳秒计。

`header = reader.header` 保存一份独立的元数据副本，关闭 Reader 后仍可使用。`RecordingInfo` 默认采用当前 UTC 时间，`start` 接受 `datetime` 显示的日期时间，也接受从 1970-01-01 起算的整数纳秒。读取 `header.start_ns` 可取得同一尺度下的完整时间戳。`header.start` 返回文件中的日期和时间，为无时区的 `datetime`，精确到微秒。`header.subsecond_ns` 返回同一时间点的秒内纳秒数。EDF+/BDF+ 保留该小数部分，普通 EDF/BDF 保存整秒。可通过 `format`、`record_duration_ns`、`record_count` 和 `discontinuous` 查看记录布局，通过 `patient`、`recording` 读取原始标识文本，Plus 文件还提供 `patient_name`、`technician` 等结构化字段。

`Writer` 会创建或覆盖指定路径。正常退出 `with` 时自动调用 `close()` 检查待写事件并回填记录数。若代码块抛出异常，Writer 仍会尝试关闭文件，并保留原始异常。若最后一条记录只写了部分通道，收尾会失败。在 `with` 之外，请显式调用 `close()` 以捕获错误。关闭成功后可以重复调用。只读属性 `writer.closed` 表示文件是否已关闭，写入中断后也可能为 `True`。

`add_event()` 和 `add_annotation()` 按添加顺序将事件写入已有完整记录的注释区。空间不足时，事件随后续完整记录一起写入。调用 `writer.flush()` 可以刷新完整记录和事件。若仍有事件排队，`flush()` 会抛出 `RuntimeError` 并保留这些事件。若只是缺少记录，可补写波形后重试。刷新成功后，暂停写入并重新打开 `Reader` 即可读取事件。文件头记录数在 `close()` 前保持为 `-1`。

已配置波形通道但没有写入样本或事件时，关闭后文件只包含文件头，记录数为 0，起始时间保留到整秒。fastbdf 可以读取这种文件，部分第三方读取器会拒绝打开。若已有待写入的事件，需要先写入至少一条完整的波形记录。

纯注释 EDF+ 和 BDF+ 文件的 `record_duration_ns` 默认为 0。添加事件时 Writer 会按需生成记录。没有事件时，关闭空文件会生成一条计时记录。

`write_physical_record` 或 `write_digital_record` 接受按通道依次拼接的一维数组；各通道每条记录的样本数相同时，也可传入形状为 `(通道数, 每通道样本数)` 的二维数组。输入须按 C 顺序连续且对齐。`int16`、`int32` 表示数字码，`float32`、`float64` 表示文件单位下的物理值。逐通道写入可按文件顺序调用 `write_physical(samples)` 或 `write_digital(samples)`，每次提交该通道在当前记录中的全部样本。

默认策略 `fastbdf.NonFinitePolicy.reject` 会在编码前检查浮点样本。遇到 NaN 或无穷值时，Writer 抛出异常，本次调用的样本均不会写入。

若采集时需要继续写入，可用 `fastbdf.Writer(path, info, non_finite=fastbdf.NonFinitePolicy.clamp)`。该策略跳过预扫描，将 NaN 和负无穷映射到物理量程下限，正无穷映射到上限。读回时无法区分替换值与真实的饱和样本。若设备用 NaN 表示缺失，请另行记录缺失区间。

`read_physical("EEG", dtype=np.float32)` 和 `read_physical_window(..., dtype=np.float32)` 在双精度标定后直接输出单精度样本。EDF 和 BDF 都支持，默认精度为 `float64`。

`read_digital_into` 接受可写、对齐且连续的 `int32` 数组。`read_physical_into` 和 `read_physical_window_into` 按目标数组的 `float32` 或 `float64` 类型输出。采样率相同的通道可以用 `read_physical_window_into` 填充「通道 × 样本」矩阵。名称须唯一，重名时按索引读取。

用 `enumerate(reader.signals)` 可以按文件顺序查看波形通道的 ID 和属性。跨多条记录读取少数通道时，按 ID 升序请求物理相邻的通道，可以减少 I/O 调用。返回的行始终按传入顺序排列。

## 按 Hz 建通道，用秒和字符串读写事件

每个通道都使用必填关键字 `sample_rate_hz`，包括 `Signal.bdf_status`。从旧接口迁移时，用每记录样本数除以记录时长（秒）。例如每半秒 128 点对应 256 Hz。

每次访问 `reader.header` 或 `writer.info` 都会返回一份新的 `RecordingInfo` 副本。要复用配置，先用 `info = reader.header` 保存副本，修改 `info.patient_code` 或 `info.record_duration_ns`，再将 `info` 传给新的 `Writer`。修改只对这份副本生效，源文件和已打开的读写器都不受影响。

`record_count` 和 `Signal.samples_per_record` 是只读结果。修改时长后，副本仍保留原来的样本数。创建新 Writer 时，会根据采样率和最终时长重新计算每条记录的样本数。复用配置不会复制波形、事件或记录数。

省略 `record_duration_ns` 或传入 `fastbdf.AUTO_RECORD_DURATION` 时，Writer 选择所有通道都能写入整数个样本的最短整数秒时长。通过 `writer.record_duration_ns` 和 `writer.signals[i].samples_per_record` 查看实际布局。

自动模式将各采样率表示为分数，以分母的最小公倍数作为记录的秒数。允许的采样率误差小于 `1e-12 Hz`。例如，`2.5000000000002 Hz` 会按 `2.5 Hz` 写入。`writer.signals[i].sample_rate_hz` 显示实际使用的值，传入的 `RecordingInfo` 保持不变。

文件头最多容纳 9,999 个通道（含注释），每通道每条记录最多 99,999,999 个样本。Writer 按完整记录分配缓冲区，大记录可能需要更多内存。EDFlib 等读取器可能拒绝过大的记录或过多的通道。若需符合 [EDF+ 的 61,440 字节上限](https://www.edfplus.info/specs/guidelines.html)，请将注释空间计入记录大小。例如 64 个 1000 Hz 通道默认使用 1 秒，显式指定 250 ms 后每条波形数据占 32,000 字节。

显式指定时长时，Writer 直接校验原始采样率，每个通道都必须能写入整数个样本。只有纯注释文件可指定零时长。以下示例将记录时长设为 0.5 秒，EEG 每条有 128 个样本，温度每条有 1 个。

```python
import fastbdf
import numpy as np

signals = [
    fastbdf.Signal("EEG", sample_rate_hz=256, unit="uV"),
    fastbdf.Signal("Temp", sample_rate_hz=2, unit="C"),
]
info = fastbdf.RecordingInfo(signals, format=fastbdf.Format.edf_plus, record_duration_ns=500_000_000)
with fastbdf.Writer("events.edf", info) as writer:
    writer.write_digital(np.zeros(128, dtype=np.int32))
    writer.write_digital(np.array([20], dtype=np.int16))
    writer.add_event(0.125, "刺激开始", duration_s=0.25)

with fastbdf.Reader("events.edf") as reader:
    event, = reader.events
    assert (event.onset_s, event.duration_s, event.text) == (0.125, 0.25, "刺激开始")
```

例如 2.5 Hz 的通道自动选择 2 秒记录，每条恰好 5 点。若显式要求 1 秒，Writer 会在打开目标文件前报错。

`add_event()` 接受相对录制起点的秒数，写入时取最近的纳秒；省略 `duration_s` 表示时长未知，`duration_s=0` 表示零时长。`reader.events` 严格按 UTF-8 解码，遇到无效字节会抛出 `UnicodeDecodeError`。需要原始字节或精确整数纳秒时，使用原有的 `reader.annotations` 和 `writer.add_annotation()`。

EDF+ 和 BDF+ 默认在每条记录中为每个注释通道预留 120 字节，包含事件正文、时间信息和分隔符。每条事件都须完整放入一条记录的一个注释通道。写长注释时可以调大容量，例如 `fastbdf.Writer(path, info, annotation_bytes_per_signal=240)`。事件放不下时，`flush()`、`close()` 或正常退出 `with` 都会报错。

## BDF 的 Status 触发通道

在 BDF 或 BDF+ 的波形通道列表末尾添加 `Status`，每个采样点用一个有符号 24 位整数记录触发状态。BioSemi 约定低 16 位为触发码，高 8 位为系统状态。下面以 1000 Hz 写入一秒内的 100 个单采样点脉冲，同时用 BDF+ 文本标注记录一条备注。

```python
import fastbdf
import numpy as np

signals = [
    fastbdf.Signal("Cz", sample_rate_hz=1000),
    fastbdf.Signal.bdf_status(sample_rate_hz=1000),
]
info = fastbdf.RecordingInfo(signals, format=fastbdf.Format.bdf_plus)
status = np.zeros(1000, dtype=np.int32)
status[5::10] = 7
with fastbdf.Writer("triggers.bdf", info) as writer:
    writer.write_digital([np.zeros_like(status), status])
    writer.add_event(0.5, "备注")
with fastbdf.Reader("triggers.bdf") as reader:
    codes = reader.read_digital("Status") & 0xffff
```
