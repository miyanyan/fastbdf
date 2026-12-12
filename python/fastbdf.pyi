import sys
from collections.abc import Sequence
from datetime import datetime
from enum import Enum
from os import PathLike
from types import TracebackType
from typing import Literal, NamedTuple, TypeAlias, TypeVar, overload

import numpy as np
from numpy.typing import NDArray

if sys.version_info >= (3, 11):
    from typing import Self
else:
    from typing_extensions import Self

_Path: TypeAlias = str | bytes | PathLike[str] | PathLike[bytes]
_Channel: TypeAlias = int | str
_Digital: TypeAlias = NDArray[np.int32]
_Physical: TypeAlias = NDArray[np.float32] | NDArray[np.float64]
_Samples: TypeAlias = NDArray[np.int16] | _Digital | _Physical
_Float = TypeVar("_Float", np.float32, np.float64)
_Float32: TypeAlias = Literal["float32", "f4", "f", "single"]
_Float64: TypeAlias = (
    type[float] | Literal["float64", "f8", "d", "double", "float"] | None
)

class Format(Enum):
    edf = 0
    bdf = 1
    edf_plus = 2
    bdf_plus = 3

class AnnotationMode(Enum):
    none = 0
    lazy = 1
    all = 2
    until_recording_ends = 3

class AnnotationPosition(Enum):
    start = 0
    middle = 1
    end = 2

class Event(NamedTuple):
    onset_s: float
    duration_s: float | None
    text: str

class Signal:
    """Specify a sample count per record or a sampling rate in Hz."""

    @overload
    def __new__(
        cls,
        label: str,
        samples_per_record: int,
        *,
        sample_rate_hz: None = None,
        unit: str = "",
        physical_range: tuple[float, float] = (-1.0, 1.0),
        digital_range: tuple[int, int] | None = None,
        transducer: str = "",
        prefilter: str = "",
    ) -> Signal: ...
    @overload
    def __new__(
        cls,
        label: str,
        samples_per_record: None = None,
        *,
        sample_rate_hz: float,
        unit: str = "",
        physical_range: tuple[float, float] = (-1.0, 1.0),
        digital_range: tuple[int, int] | None = None,
        transducer: str = "",
        prefilter: str = "",
    ) -> _RateSignal: ...
    @staticmethod
    @overload
    def bdf_status(samples_per_record: int) -> Signal: ...
    @staticmethod
    @overload
    def bdf_status(*, sample_rate_hz: float) -> _RateSignal: ...
    @property
    def label(self) -> str: ...
    @property
    def unit(self) -> str: ...
    @property
    def transducer(self) -> str: ...
    @property
    def prefilter(self) -> str: ...
    @property
    def samples_per_record(self) -> int | None: ...
    @property
    def physical_min(self) -> float: ...
    @property
    def physical_max(self) -> float: ...
    @property
    def digital_min(self) -> int | None: ...
    @property
    def digital_max(self) -> int | None: ...

class _RateSignal(Signal):
    @property
    def sample_rate_hz(self) -> float: ...
    @property
    def samples_per_record(self) -> None: ...

class RecordingInfo:
    def __init__(
        self,
        signals: Sequence[Signal],
        *,
        format: Format,
        record_duration_ns: int = 1_000_000_000,
        start: datetime | int | None = None,
    ) -> None: ...
    patient: str
    recording: str
    patient_code: str
    patient_name: str
    sex: str
    birthdate: str
    patient_additional: str
    admin_code: str
    technician: str
    equipment: str
    recording_additional: str
    subsecond_ns: int

class RecordingHeader:
    """Read-only snapshot of the recording metadata."""

    @property
    def format(self) -> Format: ...
    @property
    def start(self) -> datetime: ...
    @property
    def start_ns(self) -> int: ...
    @property
    def subsecond_ns(self) -> int: ...
    @property
    def record_duration_ns(self) -> int: ...
    @property
    def record_count(self) -> int: ...
    @property
    def declared_record_count(self) -> int: ...
    @property
    def ignored_tail_bytes(self) -> int: ...
    @property
    def discontinuous(self) -> bool: ...
    @property
    def patient(self) -> str: ...
    @property
    def recording(self) -> str: ...
    @property
    def patient_code(self) -> str: ...
    @property
    def patient_name(self) -> str: ...
    @property
    def sex(self) -> str: ...
    @property
    def birthdate(self) -> str: ...
    @property
    def patient_additional(self) -> str: ...
    @property
    def admin_code(self) -> str: ...
    @property
    def technician(self) -> str: ...
    @property
    def equipment(self) -> str: ...
    @property
    def recording_additional(self) -> str: ...
    @property
    def signals(self) -> list[Signal]: ...

class Reader:
    def __init__(
        self,
        path: _Path,
        annotation_mode: AnnotationMode = AnnotationMode.all,
        *,
        mapped: bool = False,
        record_count_policy: Literal["strict", "infer"] = "strict",
    ) -> None: ...
    def __enter__(self) -> Self: ...
    def __exit__(self, *args: object) -> None: ...
    def close(self) -> None: ...
    @property
    def header(self) -> RecordingHeader: ...
    @property
    def signals(self) -> list[Signal]: ...
    @property
    def annotations(self) -> list[tuple[int, int | None, bytes]]: ...
    @property
    def events(self) -> list[Event]: ...
    def sample_rate(self, channel: _Channel) -> float: ...
    def sample_count(self, channel: _Channel) -> int: ...
    def record_start_ns(self, record: int) -> int: ...
    def read_digital(
        self, channel: _Channel, start: int = 0, count: int | None = None
    ) -> _Digital: ...
    @overload
    def read_physical(
        self,
        channel: _Channel,
        start: int = 0,
        count: int | None = None,
        *,
        dtype: _Float64 = None,
    ) -> NDArray[np.float64]: ...
    @overload
    def read_physical(
        self,
        channel: _Channel,
        start: int = 0,
        count: int | None = None,
        *,
        dtype: type[_Float] | np.dtype[_Float],
    ) -> NDArray[_Float]: ...
    @overload
    def read_physical(
        self,
        channel: _Channel,
        start: int = 0,
        count: int | None = None,
        *,
        dtype: _Float32,
    ) -> NDArray[np.float32]: ...
    def read_digital_into(
        self, channel: _Channel, start: int, out: _Digital
    ) -> int: ...
    def read_physical_into(
        self, channel: _Channel, start: int, out: _Physical
    ) -> int: ...

    # Only index-based nanosecond windows accept positional time bounds.
    @overload
    def read_digital_window(
        self, channels: Sequence[int], start_ns: int, stop_ns: int
    ) -> list[_Digital]: ...
    @overload
    def read_digital_window(
        self, labels: Sequence[str], *, start_ns: int, stop_ns: int
    ) -> list[_Digital]: ...
    @overload
    def read_digital_window(
        self, channels: Sequence[int], *, start_s: float, stop_s: float
    ) -> list[_Digital]: ...
    @overload
    def read_digital_window(
        self, labels: Sequence[str], *, start_s: float, stop_s: float
    ) -> list[_Digital]: ...
    @overload
    def read_digital_window_into(
        self, channels: Sequence[int], start_ns: int, stop_ns: int, out: _Digital
    ) -> None: ...
    @overload
    def read_digital_window_into(
        self, labels: Sequence[str], *, start_ns: int, stop_ns: int, out: _Digital
    ) -> None: ...
    @overload
    def read_digital_window_into(
        self, channels: Sequence[int], *, start_s: float, stop_s: float, out: _Digital
    ) -> None: ...
    @overload
    def read_digital_window_into(
        self, labels: Sequence[str], *, start_s: float, stop_s: float, out: _Digital
    ) -> None: ...
    @overload
    def read_physical_window(
        self,
        channels: Sequence[int],
        start_ns: int,
        stop_ns: int,
        dtype: _Float64 = None,
    ) -> list[NDArray[np.float64]]: ...
    @overload
    def read_physical_window(
        self,
        channels: Sequence[int],
        start_ns: int,
        stop_ns: int,
        dtype: type[_Float] | np.dtype[_Float],
    ) -> list[NDArray[_Float]]: ...
    @overload
    def read_physical_window(
        self, channels: Sequence[int], start_ns: int, stop_ns: int, dtype: _Float32
    ) -> list[NDArray[np.float32]]: ...
    @overload
    def read_physical_window(
        self,
        labels: Sequence[str],
        *,
        start_ns: int,
        stop_ns: int,
        dtype: _Float64 = None,
    ) -> list[NDArray[np.float64]]: ...
    @overload
    def read_physical_window(
        self,
        labels: Sequence[str],
        *,
        start_ns: int,
        stop_ns: int,
        dtype: type[_Float] | np.dtype[_Float],
    ) -> list[NDArray[_Float]]: ...
    @overload
    def read_physical_window(
        self, labels: Sequence[str], *, start_ns: int, stop_ns: int, dtype: _Float32
    ) -> list[NDArray[np.float32]]: ...
    @overload
    def read_physical_window(
        self,
        channels: Sequence[int],
        *,
        start_s: float,
        stop_s: float,
        dtype: _Float64 = None,
    ) -> list[NDArray[np.float64]]: ...
    @overload
    def read_physical_window(
        self,
        channels: Sequence[int],
        *,
        start_s: float,
        stop_s: float,
        dtype: type[_Float] | np.dtype[_Float],
    ) -> list[NDArray[_Float]]: ...
    @overload
    def read_physical_window(
        self, channels: Sequence[int], *, start_s: float, stop_s: float, dtype: _Float32
    ) -> list[NDArray[np.float32]]: ...
    @overload
    def read_physical_window(
        self,
        labels: Sequence[str],
        *,
        start_s: float,
        stop_s: float,
        dtype: _Float64 = None,
    ) -> list[NDArray[np.float64]]: ...
    @overload
    def read_physical_window(
        self,
        labels: Sequence[str],
        *,
        start_s: float,
        stop_s: float,
        dtype: type[_Float] | np.dtype[_Float],
    ) -> list[NDArray[_Float]]: ...
    @overload
    def read_physical_window(
        self, labels: Sequence[str], *, start_s: float, stop_s: float, dtype: _Float32
    ) -> list[NDArray[np.float32]]: ...
    @overload
    def read_physical_window_into(
        self, channels: Sequence[int], start_ns: int, stop_ns: int, out: _Physical
    ) -> None: ...
    @overload
    def read_physical_window_into(
        self, labels: Sequence[str], *, start_ns: int, stop_ns: int, out: _Physical
    ) -> None: ...
    @overload
    def read_physical_window_into(
        self, channels: Sequence[int], *, start_s: float, stop_s: float, out: _Physical
    ) -> None: ...
    @overload
    def read_physical_window_into(
        self, labels: Sequence[str], *, start_s: float, stop_s: float, out: _Physical
    ) -> None: ...

class Writer:
    def __init__(
        self,
        path: _Path,
        info: RecordingInfo,
        *,
        annotation_signals: int = 1,
        annotation_bytes_per_signal: int = 120,
        annotation_position: AnnotationPosition = AnnotationPosition.end,
    ) -> None: ...
    def __enter__(self) -> Self: ...
    def __exit__(
        self,
        exc_type: type[BaseException] | None,
        exc_value: BaseException | None,
        traceback: TracebackType | None,
    ) -> None: ...
    def close(self) -> None: ...
    def finish(self) -> None: ...
    def flush(self) -> None: ...
    @property
    def records_written(self) -> int: ...
    @property
    def finished(self) -> bool: ...
    def write_samples(
        self, samples: _Samples, *, channel: int | None = None
    ) -> None: ...
    def write_record(self, samples: _Samples) -> None: ...
    def write_signals(self, signals: Sequence[_Samples]) -> None: ...
    def write_packed_record(self, data: NDArray[np.uint8]) -> None: ...
    def write_packed_records(self, data: NDArray[np.uint8]) -> None: ...
    def add_annotation(
        self, onset_ns: int, text: str | bytes, *, duration_ns: int | None = None
    ) -> None: ...
    def add_event(
        self, onset_s: float, text: str, *, duration_s: float | None = None
    ) -> None: ...
