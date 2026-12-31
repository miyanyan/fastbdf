# Python 与 NumPy

[English](python-usage.md) · [项目首页](../README.zh-CN.md)

## 一次写入完整数组

```python
import fastbdf
import numpy as np

data = np.arange(32, dtype=np.int32).reshape(2, 16)
fastbdf.write("pair.bdf", data, sample_rate_hz=8, labels=["A", "B"],
              annotations=[(0.25, "start"), (1.0, 0.125, "stimulus")])
with fastbdf.Reader("pair.bdf") as reader:
    np.testing.assert_array_equal(reader.read_digital("B"), data[1])
```

`fastbdf.write(path, data, sample_rate_hz=...)` 创建或覆盖文件，返回前完成收尾。输入为单通道一维数组或形状为 `(通道数, 样本数)` 的矩阵。所有通道共用采样率和可选的 `unit`。省略 `labels` 时依次命名为 `Ch1`、`Ch2` 等。`start` 接受 datetime 或 Unix 纳秒，默认使用当前 UTC 时间。

- `.edf` 和 `.bdf` 分别选择 EDF+ 和 BDF+。显式传入的 `format` 优先。经典 EDF 和 BDF 不支持注释。
- `int16` 和 `int32` 按数字码写入，每个码对应一个单位，超出格式范围时报错。`float32` 和 `float64` 须为有限值，写入时逐通道选择物理量程，并按格式的数字分辨率量化。
- 注释使用秒为单位，接受 `(起点, 文本)` 和 `(起点, 时长, 文本)`，也可以直接传入 `reader.annotations`。Plus 格式每条记录有一个默认的 120 字节注释通道，包含计时信息。
- 输入须按 `Writer` 的默认记录时长组成完整记录。整数采样率使用一秒记录，2.5 Hz 使用两秒记录，每条五个样本。样本不足整条记录或注释放不下时，调用会在打开文件前报错。

需要自定义记录时长、增加注释容量、流式写入、混合采样率、不同通道单位或固定量程时，使用 `Writer`。例如要以 8 Hz 写入 12 个样本，可以在 `RecordingInfo` 上设置 `record_duration_ns=500_000_000`，写成三条记录，每条四个样本。

## 读取文件与写入混合采样率

`Reader(path)` 默认使用 `fastbdf.AnnotationMode.lazy`。首次访问 `reader.annotations` 时才解析并缓存注释，此时可能报告注释格式错误。需要在打开文件时解析注释，可传入 `annotation_mode=fastbdf.AnnotationMode.all`。

`Reader(path)` 和 `Reader(path, mapped=False)` 始终按文件偏移读取。要启用只读内存映射，使用 `with fastbdf.Reader(path, mapped=True) as reader:`。Reader 在打开文件时建立映射，由操作系统按需载入页面，适合反复读取已录完文件中的短片段。请在 Reader 关闭前保持文件内容和长度不变。若无法建立映射，打开文件时会抛出异常。

如果旧代码传入了 `mapped=None` 来自动选择读取方式，请省略该参数或改传 `mapped=False`。

默认的 `fastbdf.RecordCountPolicy.strict` 要求文件在完整记录边界结束，并校验文件头声明的记录数。声明为 `-1` 表示数量未知，此时按文件长度推算。

使用 `fastbdf.Reader(path, record_count_policy=fastbdf.RecordCountPolicy.infer)` 可按文件长度读取全部完整记录，即使其数量多于或少于声明值。`reader.header.declared_record_count` 保留声明值，`record_count` 是实际可读条数，`ignored_tail_bytes` 是跳过的末尾字节数。例如，文件头声明有 3 条、数据区只有 2 条半时，Reader 会读出前 2 条，并报告第 3 条已写入的字节数。两个策略都只读源文件，使用相同的文件头和注释解析规则。

对于仍在追加的连续 EDF/BDF 文件，使用普通偏移读取。写端调用 `writer.flush()` 后，读端可调用 `reader.refresh()`，返回本次新增的完整记录数（无新增时为 0）。末尾不足一条记录的字节不可读，`reader.header.ignored_tail_bytes` 会报告其长度。若打开时可能已存在半条记录，请使用 `RecordCountPolicy.infer`；默认严格打开策略不变。

```python
with fastbdf.Reader(path, record_count_policy=fastbdf.RecordCountPolicy.infer) as reader:
    # 采集进程独立追加记录，并调用 writer.flush()。
    first = reader.sample_count(0)
    if reader.refresh():
        samples = reader.read_digital(0, fastbdf.SampleRange(first, reader.sample_count(0)))
```

`refresh()` 使用已打开的文件句柄，不重新打开路径，不支持内存映射、非连续文件或文件截断，且通道布局不得变化。首条完整 Plus 记录出现时会更新实际起始时间的小数秒部分。软件注释的记录范围和文件头声明的记录数仍以打开时为准，若需要更新请重新打开 Reader。此前返回的 header 快照不变。不得与同一 Reader 的其他操作并发调用。

在源码目录运行 `python -m pip install .`，需要 Python 3.10+ 和 C++20 编译器。下面用 Python 一次写入两个通道各自的整段数组，再回读样本和注释。物理值保留文件头标明的单位。示例用整数纳秒写入，再分别以纳秒和秒读取。

```python
import fastbdf
import numpy as np

signals = [fastbdf.Signal("Fp1", sample_rate_hz=4, unit="uV"), fastbdf.Signal("Temp", sample_rate_hz=1, unit="C")]
info = fastbdf.RecordingInfo(signals, format=fastbdf.Format.bdf_plus)
fp1_codes = np.array([-200, 0, 200, 400, 300, 100, 0, -100], dtype=np.int32)
temp_codes = np.array([20, 21], dtype=np.int16)
with fastbdf.Writer("python-example.bdf", info) as writer:
    writer.write_digital([fp1_codes, temp_codes])
    writer.add_annotation(onset_ns=250_000_000, text=b"stimulus")

with fastbdf.Reader("python-example.bdf") as reader:
    fp1, temp = reader.read_physical(["Fp1", "Temp"], fastbdf.TimeRange(0, 1), as_list=True)
    codes = reader.read_digital("Fp1", fastbdf.SampleRange(0, 4))
    np.testing.assert_array_equal(codes, [-200, 0, 200, 400])
    assert (len(fp1), len(temp)) == (4, 1)
    (annotation,) = reader.annotations

assert annotation.onset_ns == 250_000_000
assert annotation.onset_s == 0.25
assert annotation.text_bytes == b"stimulus"
assert annotation.text == "stimulus"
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

`read_physical` 读取文件单位下的物理值，默认输出 `float64`。传入 `dtype=np.float32` 可在双精度标定后直接输出单精度样本。`read_digital` 默认输出 `int32` 数字码。EDF 和 EDF+ 可以用 `reader.read_digital(dtype=np.int16)`，每个样本占 2 字节。BDF 和 BDF+ 即使读取空范围也要求 `int32`。

```python
with fastbdf.Reader("python-example.bdf") as reader:
    rows = reader.read_physical(as_list=True)  # 文件顺序，保留各通道采样率
    codes = reader.read_digital("Fp1", fastbdf.SampleRange(1, 3))
    window = fastbdf.TimeRange(0, 1)
    ids = ["Fp1", "Temp"]
    buffers = [np.empty(reader.sample_count(ch, window), np.float32) for ch in ids]
    reader.read_physical(ids, window, out=buffers)
```

省略通道时读取全部波形通道。单个索引或唯一标签返回一维数组。传入序列时按请求顺序返回形状为 `(通道数, 样本数)` 的矩阵，重复项也会保留。空选择返回 `(0, 0)`。矩阵要求采样率相同。混合采样率请传 `as_list=True` 或用 `out` 提供一维数组列表。重名时请使用索引。

省略范围时读完整路。两种范围均左闭右开。`TimeRange(start_s, stop_s)` 使用相对第一条记录的秒数，四舍五入到纳秒。精确指定整数纳秒用 `TimeRange.from_ns(start_ns, stop_ns)`。时间窗跳过采集中断。`reader.record_start_ns(i)` 返回包含间断的相对记录起点。`SampleRange(start, stop)` 按各通道原生采样点计数，省略 `stop` 读到末尾。超过末尾的结束位置会截短，起点在末尾时返回空数组，越过末尾则报错。

`out` 接受可写、对齐且 C 连续的数组或互不重叠的数组列表。每行须匹配实际长度，各行类型须相同。两种读取方法都从 `out` 推断输出类型，显式指定的 `dtype` 须与之匹配。读满时返回原对象。单通道 `SampleRange(start)` 使用输出容量作为读取上限，遇到文件尾返回有效前缀视图，尾部不变。关闭 Reader 后数组仍可使用。

`TimeRange` 同时提供 `start_s`、`stop_s` 和精确的整数 `start_ns`、`stop_ns`。秒和纳秒构造方式在起点为负或终点早于起点时都会抛出 `ValueError`。

`reader.sample_time(channel, index)` 返回相对第一条记录的 `SampleTime`，计入采集中断。`t.seconds` 为浮点近似值。精确时间为 `t.whole_nanoseconds + t.numerator / t.denominator` 纳秒。例如 3 Hz 通道的第 2 个样本（下标 1）位于 333,333,333 又 1/3 纳秒处。

`reader.sample_index_at_or_after(channel, time_ns)` 用经过的整数纳秒定位样本。查询时间落在间断内时，返回下一个样本的下标。超过最后一个样本时，返回该通道的样本总数。两种查询都接受通道下标或唯一标签。EDF+D 和 BDF+D 的 `reader.record_onsets_ns` 是文件里的原始记录起点，含首条记录的亚秒偏移。连续文件中该列表为空。

`header = reader.header` 保存一份独立的元数据副本，关闭 Reader 后仍可使用。`RecordingInfo` 默认采用当前 UTC 时间，`start` 接受 `datetime` 显示的日期时间，也接受从 1970-01-01 起算的整数纳秒。读取 `header.start_ns` 可取得同一尺度下的完整时间戳。`header.start` 返回文件中的日期和时间，为无时区的 `datetime`，精确到微秒。`header.subsecond_ns` 返回同一时间点的秒内纳秒数。EDF+/BDF+ 保留该小数部分，普通 EDF/BDF 保存整秒。可通过 `format`、`record_duration_ns`、`record_count` 和 `discontinuous` 查看记录布局，通过 `patient`、`recording` 读取原始标识文本，Plus 文件还提供 `patient_name`、`technician` 等结构化字段。

`Writer` 会创建或覆盖指定路径。正常退出 `with` 时自动调用 `close()` 检查待写注释并回填记录数。若代码块抛出异常，Writer 仍会尝试关闭文件，并保留原始异常。若最后一条记录只写了部分通道，收尾会失败。在 `with` 之外，请显式调用 `close()` 以捕获错误。关闭成功后可以重复调用。只读属性 `writer.closed` 表示文件是否已关闭，写入中断后也可能为 `True`。

`add_annotation()` 按添加顺序将注释写入已有完整记录的注释区。空间不足时，注释随后续完整记录一起写入。调用 `writer.flush()` 可以刷新完整记录和注释。若仍有注释排队，`flush()` 会抛出 `RuntimeError` 并保留这些注释。若只是缺少记录，可补写波形后重试。刷新成功后，暂停写入并重新打开 `Reader` 即可读取注释。文件头记录数在 `close()` 前保持为 `-1`。

已配置波形通道但没有写入样本或注释时，关闭后文件只包含文件头，记录数为 0，起始时间保留到整秒。fastbdf 可以读取这种文件，部分第三方读取器会拒绝打开。若已有待写入的注释，需要先写入至少一条完整的波形记录。

纯注释 EDF+ 和 BDF+ 文件的 `record_duration_ns` 默认为 0。添加注释时 Writer 会按需生成记录。没有注释时，关闭空文件会生成一条计时记录。

`write_physical_record` 或 `write_digital_record` 接受按通道依次拼接的一维数组；各通道每条记录的样本数相同时，也可传入形状为 `(通道数, 每通道样本数)` 的二维数组。输入须按 C 顺序连续且对齐。`int16`、`int32` 表示数字码，`float32`、`float64` 表示文件单位下的物理值。逐通道写入可按文件顺序调用 `write_physical(samples)` 或 `write_digital(samples)`，每次提交该通道在当前记录中的全部样本。

默认策略 `fastbdf.NonFinitePolicy.reject` 会在编码前检查浮点样本。遇到 NaN 或无穷值时，Writer 抛出异常，本次调用的样本均不会写入。

若采集时需要继续写入，可用 `fastbdf.Writer(path, info, non_finite=fastbdf.NonFinitePolicy.clamp)`。该策略跳过预扫描，将 NaN 和负无穷映射到物理量程下限，正无穷映射到上限。读回时无法区分替换值与真实的饱和样本。若设备用 NaN 表示缺失，请另行记录缺失区间。

用 `enumerate(reader.signals)` 可以按文件顺序查看波形通道的 ID 和属性。跨多条记录读取少数通道时，按 ID 升序请求物理相邻的通道，可以减少 I/O 调用。返回的行始终按传入顺序排列。

`info.signals`、`reader.signals` 和 `writer.signals` 返回元组快照。在打开 Writer 前调用 `info.add_signal(signal)` 追加通道，已有快照保持不变。`signal.physical_range` 和 `signal.digital_range` 返回与构造参数相同的端点元组。省略数字量程时，`digital_range` 在创建 Writer 前为 `None`，之后可在 `writer.signals` 中查看按文件格式确定的量程。

C++ 抛出的异常在 Python 中为 `fastbdf.Error`，可用 `RuntimeError` 捕获。`exc.code` 对应 `fastbdf.Errc` 的 `invalid_argument`、`invalid_file`、`io` 或 `invalid_state`，无需解析错误消息。Python 参数类型和取值检查仍可抛出 `TypeError` 或 `ValueError`。

## 按 Hz 建通道，用秒和字符串读写注释

每个通道都使用必填关键字 `sample_rate_hz`，包括 `Signal.bdf_status`。从旧接口迁移时，用每记录样本数除以记录时长（秒）。例如每半秒 128 点对应 256 Hz。

每次访问 `reader.header` 或 `writer.info` 都会返回一份新的 `RecordingInfo` 副本。要复用配置，先用 `info = reader.header` 保存副本，修改 `info.patient_code` 或 `info.record_duration_ns`，再将 `info` 传给新的 `Writer`。修改只对这份副本生效，源文件和已打开的读写器都不受影响。

`record_count` 和 `Signal.samples_per_record` 是只读结果。修改时长后，副本仍保留原来的样本数。创建新 Writer 时，会根据采样率和最终时长重新计算每条记录的样本数。复用配置不会复制波形、注释或记录数。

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
marker = fastbdf.Annotation(onset_s=0.125, text="刺激开始", duration_s=0.25)
with fastbdf.Writer("annotations.edf", info) as writer:
    writer.write_digital(np.zeros(128, dtype=np.int32))
    writer.write_digital(np.array([20], dtype=np.int16))
    writer.add_annotation(marker)

with fastbdf.Reader("annotations.edf") as reader:
    (annotation,) = reader.annotations
    assert annotation == marker
    assert annotation.duration_ns == 250_000_000
```

例如 2.5 Hz 的通道自动选择 2 秒记录，每条恰好 5 点。若显式要求 1 秒，Writer 会在打开目标文件前报错。

`reader.annotations` 返回只读的 `fastbdf.Annotation` 对象列表。关闭 Reader 后，这些对象仍可使用。每条注释都保留整数纳秒和原始文本字节。

| 属性 | 返回值 |
| --- | --- |
| `onset_s`、`duration_s` | 浮点秒，起点相对于录制开始时间 |
| `onset_ns`、`duration_ns` | 整数纳秒 |
| `text` | 访问时按 UTF-8 严格解码，遇到无效字节会抛出 `UnicodeDecodeError` |
| `text_bytes` | 原始字节，无需解码 |

`fastbdf.Annotation` 和 `writer.add_annotation` 接受相同的关键字参数。使用 `onset_s`、`duration_s` 和字符串文本时，时间取最近的纳秒。使用 `onset_ns`、`duration_ns` 时，文本可传入 `str` 或 `bytes`。起点和时长须使用相同单位。省略时长表示未知（`None`），传入 `0` 表示零时长。

复制注释时，可直接调用 `writer.add_annotation(annotation)` 或把列表传给 `fastbdf.write(..., annotations=annotations)`，保留整数时间和原始字节。

EDF+ 和 BDF+ 默认在每条记录中为每个注释通道预留 120 字节，包含注释正文、时间信息和分隔符。每条注释都须完整放入一条记录的一个注释通道。写长注释时可以调大容量，例如 `fastbdf.Writer(path, info, annotation_bytes_per_signal=240)`。注释放不下时，`flush()`、`close()` 或正常退出 `with` 都会报错。

## 文件头匿名化

```python
import fastbdf

fastbdf.anonymize("input.edf", "copy.edf")
```

目标文件必须不存在。若要直接修改原文件，先关闭所有读写器，再调用 `fastbdf.anonymize("input.edf", inplace=True)`。原地写入没有原子性保证，中断时文件头可能只改了一部分。

两种方式都会先校验文件头和记录数，再清除患者信息和录制信息（包括附加文本），将开始日期和时间的整秒部分设为 `2000-01-01 00:00:00`。Plus 格式用 `X` 填充未知标识。亚秒偏移、采集中断、波形和注释均逐字节保留，也适用于 EDF+D 和 BDF+D。

**分享前请检查其余元数据。** 仅修改文件偏移 8 至 183 的字节。通道标签、其他通道信息和注释文本中仍可能含有身份信息。

## BDF 的 Status 触发通道

在 BDF 或 BDF+ 的波形通道列表末尾添加 `Status`，每个采样点用一个有符号 24 位整数记录触发状态。BioSemi 约定低 16 位为触发码，高 8 位为系统状态。下面以 1000 Hz 写入一秒内的 100 个单采样点脉冲，同时用 BDF+ 文本标注记录一条备注。

```python
import fastbdf
import numpy as np

eeg = fastbdf.Signal("Cz", sample_rate_hz=1000)
info = fastbdf.RecordingInfo([eeg], format=fastbdf.Format.bdf_plus)
info.add_signal(fastbdf.Signal.bdf_status(sample_rate_hz=1000))
status = np.zeros(1000, dtype=np.int32)
status[5::10] = 7
with fastbdf.Writer("triggers.bdf", info) as writer:
    writer.write_digital([np.zeros_like(status), status])
    writer.add_annotation(onset_s=0.5, text="备注")
with fastbdf.Reader("triggers.bdf") as reader:
    words = reader.read_digital(fastbdf.BDF_STATUS_LABEL)
    codes = words & 0xFFFF
    system = (words & 0xFF0000) >> 16
```

`read_digital` 将有符号 24 位样本扩展为 `int32`。读取 [BioSemi 状态位](https://www.biosemi.com/faq/trigger_signals.htm)时，先用 `0xFF0000` 取出第 16 至 23 位再右移。即使第 23 位为 1，结果仍在 0 到 255 之间。只需要原始值时，直接使用 `words`。
