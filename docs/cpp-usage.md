# C++ 读写与格式细节

## 读取混合采样率的波形

`Reader(path)` 默认使用 `FileAccess::positional`，始终按文件偏移读取。反复读取已录完文件中的短片段时，可使用 `fastbdf::Reader reader(path, fastbdf::AnnotationMode::lazy, fastbdf::FileAccess::mapped);`。第三个参数选择文件访问方式，第二个参数独立控制注释的加载时机。映射模式在构造时建立只读内存映射，若失败会抛出异常。请在 Reader 存续期间保持文件内容和长度不变。

第四个参数 `fastbdf::RecordCountPolicy` 控制记录数校验。默认的 `strict` 要求文件在完整记录边界结束，且完整记录数与文件头声明值一致。声明为 `-1` 表示数量未知，此时按文件长度推算。

`fastbdf::Reader file(path, fastbdf::AnnotationMode::lazy, fastbdf::FileAccess::positional, fastbdf::RecordCountPolicy::infer);` 按文件长度读取全部完整记录，即使其数量多于或少于声明值。`file.declared_record_count()` 保留头部原值，`file.record_count()` 返回实际可读条数，`file.ignored_tail_bytes()` 返回跳过的末尾字节数（末尾对齐时为零）。两个策略都只读源文件，使用相同的文件头和注释解析规则。

```cpp
#include <chrono>
#include <vector>

#include <fastbdf/fastbdf.hpp>
using namespace std::chrono_literals;

fastbdf::Reader file("night.bdf");
auto ids = file.select_unique({"Fp1", "Temp"});
std::vector<std::vector<double>> values;
file.read_physical_into(ids, {30s, 40s}, values);
// 处理完当前窗口后，下一页可以复用相同的行缓冲区。
file.read_physical_into(ids, {40s, 50s}, values);
```

`values[i]` 对应 `ids[i]`，各通道保留自己的样本数。时间相对于实际记录起点，窗口包含起点并排除终点。窗口跨过文件尾时只写入剩余样本，完全在文件尾之后时各行为空。通道 ID 从 0 开始，仅计入普通信号。标签有重名时可以遍历 `signals()` 选择 ID。

迁移原先的 `read_physical(ids, range)` 或 `read_digital(ids, range)` 调用时，先声明输出变量，再将它作为第三个参数传给对应的 `*_into` 方法。`read_digital_into` 接受 `std::int32_t` 行。`read_physical_into` 接受 `double` 或 `float` 行，后者在双精度标定后直接写出每个 4 字节的单精度样本。

二维 vector 会自动调整大小。每行增长时新增的元素会初始化为零，连续读取每行大小不变的窗口可以直接覆盖已有元素。要直接写入自己的存储，可以传 `std::span<std::span<T>>`。每个请求通道对应一行，行长为 `file.sample_index_at_or_after(id, range.end) - file.sample_index_at_or_after(id, range.begin)`。Reader 在写入样本前检查所有行长，长度不符时抛出 `fastbdf::Error`。

例如，已知连续一秒内 Fp1 有 256 个样本、Temp 有 1 个样本，可以直接填充两个数组，首次读取就省去清零。

```cpp
#include <array>
#include <span>

std::array<double, 256> fp1;
std::array<double, 1> temp;
std::array<std::span<double>, 2> rows{fp1, temp};
file.read_physical_into(ids, {0s, 1s}, rows);
```

`file.signals()` 按文件顺序列出波形通道，`file.signals()[id].label` 就是该 ID 的标签。跨多条记录读取少数通道时，优先按 ID 升序请求物理相邻的通道。例如，显示顺序为 `[3, 2, 1, 0]` 时，可以按 `[0, 1, 2, 3]` 读取，再反向遍历结果。EDF+/BDF+ 的注释通道不占波形 ID，所以相邻 ID 在文件中也可能隔着注释区。

EDF 和 BDF 共用编译期 SIMD 开关。x86-64 默认使用 SSE2。EDF 在 16 位通道中限幅后扩展，BDF 先解包 24 位样本再限幅。AVX2 编译目标还能每次标定四个双精度物理量。对于 BDF，目标支持 SSSE3 时可用字节重排指令解包，例如 GCC 或 Clang 的 `-mssse3`。支持 `/arch:SSE4.2` 的 MSVC 可用该选项启用字节重排。部署机器须支持构建时指定的目标。其他架构使用普通 C++ 实现。要关闭显式 SIMD，可在配置 fastbdf 时设置 CMake 选项 `-DFASTBDF_USE_SIMD=OFF`，或在直接使用头文件时定义 `FASTBDF_USE_SIMD=0`。由于 fastbdf 是纯头文件库，同一程序中包含它的翻译单元应使用一致的 SIMD 设置和目标指令集。

对于已有的样本，`file.sample_time(id, index)` 返回相对于第一条记录的精确采样时间，包含记录间断。结果由 `std::chrono::nanoseconds` 类型的 `whole_nanoseconds` 和额外的 `numerator / denominator` 纳秒组成。例如，1 秒记录内有 3 个样本时，下标 1 对应 333,333,333 个整纳秒加 1/3 纳秒。

```cpp
std::array<std::int32_t, 4096> chunk;
auto cursor = file.cursor(ids[0]);
cursor.seek(-512, std::ios_base::end);  // 该通道至少有 512 个样本
auto n = cursor.read(chunk);    // 只使用 chunk 的前 n 个元素
```

`file.read_at(id, first, out)` 支持按绝对位置并发读取。`out` 可以是可写数组、`std::vector` 或 `std::span`；`std::int32_t` 接收数字码，`double` 接收物理值。返回值是实际读取的样本数。每个 `Cursor` 独立维护位置，支持 `seek/tell/rewind`。游标借用 Reader，须在 Reader 移动或销毁前结束使用。多个游标可以独立读取同一通道。

## 读取到矩阵

`MatrixView<T>` 借用调用方的存储，以 `(通道, 样本)` 为逻辑坐标。矩阵行数须等于请求的通道数，列数须等于窗口内每个通道的实际样本数。数字码使用 `std::int32_t`，物理值使用 `float` 或 `double`。下面从两个 512 Hz 的通道读取连续一秒，结果按采样点交错排列。

```cpp
std::array<double, 2 * 512> buffer;
auto ids = file.select_unique({"Fp1", "Fp2"});
auto view = fastbdf::MatrixView<double>::column_major(buffer, 2, 512);
file.read_physical_into(ids, {0s, 1s}, view);
// buffer[0]、buffer[1] 分别是 Fp1、Fp2 的第一个样本。
```

| 构造方式 | 元素 `(c, s)` 的位置 |
| --- | --- |
| `row_major(buffer, channels, samples)` | `buffer[c * samples + s]` |
| `column_major(buffer, channels, samples)` | `buffer[s * channels + c]` |
| `strided(buffer, channels, samples, channel_stride, sample_stride)` | `buffer[c * channel_stride + s * sample_stride]` |

要写入子矩阵，传入从其首元素开始的 `std::span`，并保留原矩阵的步长。例如，`strided(std::span(buffer).subspan(4), 2, 100, 512, 1)` 写入两行各 100 点，两个行首相距 512 个元素。步长以元素为单位，支持非负值。所有实际元素必须在存储范围内且彼此互不重叠。视图可以复用，底层存储须在读取期间有效。

已有按「通道 × 样本」排列的 Eigen 矩阵时，把整块存储 `std::span(matrix.data(), matrix.size())` 传入相应工厂即可。默认的 `Eigen::MatrixXd` 使用 `column_major`，显式指定 `Eigen::RowMajor` 时使用 `row_major`。

构造视图时检查布局，读取时先核对所有通道的样本数，形状不匹配会在写入前抛出 `fastbdf::Error`。窗口跨过文件末尾或采集中断时，以实际存在的样本为准。各通道长度不同的窗口继续使用前述逐通道 vector 或 span。

## 写入并补记事件

每个 `Writer` 实例从创建到销毁均由同一个线程顺序操作，包括写样本、登记事件、调用 `flush()` 和 `close()`。不同线程可以各自使用独立的 Writer 写不同文件。

```cpp
#include <array>

#include <fastbdf/fastbdf.hpp>
using namespace std::chrono_literals;

fastbdf::RecordingInfo info{.format = fastbdf::Format::bdf_plus};
info.add_signal({.label = "Fp1", .unit = "uV", .physical_range = {-100, 100}, .sample_rate_hz = 4});
info.add_signal({.label = "Temp", .unit = "C", .sample_rate_hz = 1});

auto writer = fastbdf::Writer::create("new.bdf", info);
writer.write_record(std::array<std::int32_t, 5>{-200, 0, 200, 400, 20});
writer.add_annotation({250ms, std::nullopt, "stimulus"});
writer.close();
```

写入时只需用 `sample_rate_hz` 指定每个通道的采样率。原先以每记录样本数配置的通道，按「每记录样本数 ÷ 记录时长（秒）」换算。例如原来每 500 ms 写 128 点，现在填写 256 Hz。

`RecordingInfo::record_duration` 是 `std::chrono::nanoseconds`，默认值为 `fastbdf::auto_record_duration`。Writer 在创建时选择所有通道都能写入整数个样本的最短整数秒时长。

自动模式将各采样率表示为分数，以分母的最小公倍数作为记录的秒数。允许的采样率误差小于 `1e-12 Hz`。例如，`2.5000000000002 Hz` 会按 `2.5 Hz` 写入。`writer.info().signals[i].sample_rate_hz` 显示实际使用的值，传入的 `RecordingInfo` 保持不变。

文件头最多容纳 9,999 个通道（含注释），每通道每条记录最多 99,999,999 个样本。Writer 按完整记录分配缓冲区，大记录可能需要更多内存。EDFlib 等读取器可能拒绝过大的记录或过多的通道。若需符合 [EDF+ 的 61,440 字节上限](https://www.edfplus.info/specs/guidelines.html)，请将注释空间计入记录大小。例如 64 个 1000 Hz 通道默认使用 1 秒，显式指定 250 ms 后每条波形数据占 32,000 字节。

显式指定时长时，Writer 直接校验原始采样率。例如 2.5 Hz 和 1 Hz 的通道会自动选择 2 秒，每条分别写入 5 点和 2 点。显式设置 `info.record_duration = 1s` 时，2.5 Hz 无法得到整数个样本，`Writer::create` 会在打开目标文件前抛出 `fastbdf::Error`。只有纯注释文件可指定 `0ns`。

`writer.info()` 和 `reader.header()` 都返回 `const fastbdf::RecordingInfo&`，通道类型统一为 `SignalSpec`。新建通道的 `samples_per_record` 默认为 0，仅用于查看结果。通过 `writer.info().record_duration` 和 `writer.info().signals[i].samples_per_record` 获取实际布局，原始配置保持不变。

可以直接将 `reader.header()` 传给 `Writer::create` 复用文件配置。要调整时长，先用 `auto info = reader.header();` 复制配置，再修改 `info.record_duration`。创建 Writer 时始终根据采样率和最终时长重新计算样本数，忽略传入的 `samples_per_record`。

`create` 会覆盖目标路径。`info.start` 是一个纳秒精度的时间点，默认取 `system_clock::now()`。EDF+/BDF+ 将整秒写入文件头，将小数秒写入第一条记录的计时标注。普通 EDF/BDF 只保存整秒。省略 `digital_range` 时，`Writer::create` 按最终格式选取完整的 16 位或 24 位数字范围。通道也可以显式指定较窄的标定，例如 `.digital_range = fastbdf::DigitalRange{-32768, 32767}`。创建后可通过 `writer.info().signals` 查看实际采用的范围。整记录写入使用 `write_record(samples)`，样本按文件通道顺序连续排列。设备已输出小端样本时，`write_packed_record` 可直接接收普通通道字节，注释通道由库插入。

默认策略 `fastbdf::NonFinitePolicy::reject` 会在编码前检查浮点样本。遇到 NaN 或无穷值时，Writer 抛出异常，本次调用的样本均不会写入。

若采集时需要继续写入，可用 `fastbdf::Writer::create(path, info, {.non_finite = fastbdf::NonFinitePolicy::clamp})`。该策略跳过预扫描，将 NaN 和负无穷映射到物理量程下限，正无穷映射到上限。读回时无法区分替换值与真实的饱和样本。若设备用 NaN 表示缺失，请另行记录缺失区间。

设备一次提供多条预编码记录时，调用 `write_packed_records(std::span<const std::byte>)`。按时间顺序拼接完整记录，每条内部按文件通道顺序排列，仅传入波形通道。每条的字节数等于所有波形通道的 `samples_per_record` 之和乘以 2（EDF）或 3（BDF）。例如 16 通道、每条每通道 256 点的 BDF，每条占 12 KiB。当 `buffer` 的前 60 KiB 已填入 5 条记录时，可以一次提交这段数据。

```cpp
writer.write_packed_records(std::span{buffer}.first(5 * 16 * 256 * 3));
```

由调用者决定一批攒几条以及何时提交。Writer 在调用返回前将本批交给底层流，此后可立即复用输入。空批次写入零条，末尾有残缺记录时整批报错。逐通道写到一半时需先补齐当前记录。

逐通道写入使用 `write_samples(samples)`，也可以用 `write_samples(channel, samples)` 显式核对通道顺序。每次传入该通道一条记录的样本。两种写入方式都支持 C 数组、`std::array`、`std::vector` 和 `std::span` 等连续范围。`std::int16_t` 和 `std::int32_t` 按数字码写入，`float` 和 `double` 按物理值标定，换算使用双精度。

批量写入使用 `write_signals(channels)`。按文件顺序为每个波形通道提供一段连续样本，各通道的采样率可以不同，但必须对应相同数量的完整记录。同类型通道可以直接传入 `std::vector<std::vector<float>>` 或 `std::vector<std::span<const double>>`。混合类型通道使用 `std::vector<fastbdf::Writer::SignalSamples>`。例如上面的 Fp1 和 Temp 通道可以一次写入两条记录。

```cpp
const std::vector<std::vector<std::int32_t>> channels{
    {-200, 0, 200, 400, -100, 0, 100, 200},
    {20, 21},
};
writer.write_signals(channels);
```

实时采集时，若各通道采样率相同，可用 `write_chunk` 提交任意长度的数据块。把各通道的样本按文件顺序拼成一维数组，每个通道的样本数相同。例如两个通道每条记录各需 4 个样本，可以分两次写入。

```cpp
fastbdf::RecordingInfo stream_info;
stream_info.add_signal({.label = "L", .samples_per_record = 4});
stream_info.add_signal({.label = "R", .samples_per_record = 4});
auto stream = fastbdf::Writer::create("stream.edf", stream_info);
const std::int16_t first[]{1, 2, 3, 11, 12, 13};
const std::int16_t next[]{4, 14};
stream.write_chunk(first);
stream.write_chunk(next);  // 完成一条记录，两个通道分别为 1–4 和 11–14。
stream.close();
```

调用返回后即可复用输入。Writer 至多保留一条未写完的记录。若显式调用 `close()` 时记录不完整，异常会提示每个通道缺多少个样本。用 `write_chunk` 补齐后，可以重试 `close()` 或切换到其他写入方式。

`close()` 检查最后一条记录是否完整，写回事件和记录数，刷新缓冲区并关闭文件。成功后可以重复调用。需要提前刷出完整记录时可调用 `flush()`，此时事件和记录数仍待写回。

Writer 析构时会尝试调用 `close()`，即使正在因异常展开栈也会尝试收尾。析构函数不会抛出异常。若最后一条记录只写了部分通道，收尾仍会失败。要确认收尾成功，请显式调用 `close()` 并处理异常。`is_open()` 仅表示文件是否仍打开。

写入期间内存保存尚待写回的事件。EDF+ 和 BDF+ 默认每条记录预留一个 120 字节的注释通道。需要更多空间时，在创建 Writer 前调大 `WriterOptions::annotation_bytes_per_signal`，例如设为 240；EDF+ 取 2 的倍数，BDF+ 取 3 的倍数。

## 格式与兼容行为

在 BDF 或 BDF+ 的波形通道列表末尾调用 `info.add_signal(fastbdf::SignalSpec::bdf_status(1000))`，即可添加采样率为 1000 Hz 的 `Status` 通道。使用 `write_samples` 或 `write_signals` 写入有符号 24 位范围内的 `std::int32_t` 样本。读取时用 `reader.select_unique(fastbdf::bdf_status::label)` 和整数版 `read_at`。用 `word & fastbdf::bdf_status::trigger_mask` 取低 16 位触发码，用 `(word & fastbdf::bdf_status::system_mask) >> 16` 取高 8 位系统状态。BDF+ 中可同时用 `add_annotation` 记录文本事件。

| 能力 | 行为 |
|---|---|
| 经典 EDF、BDF | 读写 16 位或 24 位小端信号，保留经典 patient 和 recording 字段 |
| 连续 EDF+、BDF+ | 读写结构化元数据、负增益、亚秒起点、混合采样率、UTF-8 事件、多注释通道及仅含注释的文件 |
| 不连续 EDF+D、BDF+D | 可读取有正记录时长的波形，`record_start(r)` 返回考虑间断后的相对时间。时间窗跳过间断，不填充样本。Writer 输出连续记录。零记录时长仅支持纯注释文件 |
| 数值 | digital 输出按头部数字范围截断；physical 依据头部标定转换。physical 写入将物理端点精确映射到对应数字端点，越界值饱和，区间内换算后向零取整。packed 写保留输入字节 |
| 时间与编码 | 时间使用标准 `std::chrono::nanoseconds`，精度为 1 ns。事件缺失时长用 `std::nullopt`，零时长用 `std::chrono::nanoseconds{0}`。事件正文统一使用 `std::string`。调用方负责提供符合 EDF+ 规范的 UTF-8 字节。头部字段由调用方提供可打印 ASCII 字节 |
| 注释读取 | 默认 `lazy` 在首次访问 `annotations()` 时加载。`none` 跳过事件，`all` 在打开时加载全部，`until_recording_ends` 复现 EDFlib 的停止标记规则。延迟加载时，连续记录的首次打开只需读取头部和第一条记录的计时信息；不连续记录要建立时间索引 |
| 错误与文件生命周期 | 捕获 `fastbdf::Error` 并查看 `code()`。应用直接持有 `Reader` 和 `Writer`；读完后释放 Reader，写完后调用 `Writer::close()` |

连续记录的总时长可以超出 `std::chrono::nanoseconds` 的表示范围。按样本下标仍可读取末尾波形；若请求的记录起点超出范围，`record_start(r)` 会抛出 `fastbdf::Error`。时间窗的两个端点及解析的 EDF+/BDF+ 时间戳仍须能用 `std::chrono::nanoseconds` 表示。

EDFlib 的 `*_hr` 注释写函数接收微秒，旧函数接收 100 微秒单位，迁移时使用相应的 `std::chrono::duration` 转换。EDFlib 用户从原生 C++ 接口迁移，本项目不导出其 C ABI。

### 与 EDFlib 1.27 交换文件

上游 50 个公开函数对应的 C++ 用法、已验证行为和待补测试见 [EDFlib 1.27 功能对照表](edflib-1.27.md)。

双向测试覆盖连续 EDF+ 和 BDF+。测试用 EDFlib 生成文件，由 fastbdf 读取实际头部、样本和事件并重新生成文件，最后由 EDFlib 打开并核对。经典 EDF、BDF 可以由 fastbdf 生成后交给 EDFlib 读取；EDFlib 的写接口只生成 Plus 格式。

- 空描述事件保留起点、时长和顺序。每条记录开头专门用于计时的空描述不会计入事件数。
- 事件时间的小数部分保留至纳秒，超过 9 位的小数向零截断。fastbdf 解析完整的 TAL 时间字段，不采用 EDFlib 持续时间的前 15 字符限制；与 EDFlib 交换文件时应注意其时间精度及解析范围。
- 调用方提供 UTF-8 事件正文，fastbdf 保留全文及 TAB、LF、CR。每条带时间戳的注释列表（TAL）须完整放入一条记录的一个注释通道，容量包含时间戳、分隔符和结束字节。首个注释通道还要给记录计时 TAL 留出空间。容量不足时 `close()` 报错。写入遇到 NUL 提前结束，其余禁止的 ASCII 控制字符替换为句点。读取不校验 UTF-8 编码，但会拒绝正文中禁止的 ASCII 控制字符。
- 交给 EDFlib 1.27 读取时，调用方须将每条正文控制在 512 个 UTF-8 字节以内才能完整读回；若还需用 EDFlib 1.27 的写入接口重新导出，上限为 40 字节。多字节字符按编码后的字节数计算。
- 结构化患者和记录字段中的附加说明保留原有下划线及内部空格。
- 有波形通道的文件必须写完至少一条记录才能成功 `close()`。可在补齐后重试。
