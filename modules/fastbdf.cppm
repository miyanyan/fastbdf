module;

#include <fastbdf/fastbdf.hpp>

export module fastbdf;

export namespace fastbdf
{
using ::fastbdf::Annotation;
using ::fastbdf::AnnotationMode;
using ::fastbdf::AnnotationPosition;
using ::fastbdf::DigitalRange;
using ::fastbdf::DigitalSample;
using ::fastbdf::Errc;
using ::fastbdf::Error;
using ::fastbdf::FileAccess;
using ::fastbdf::Format;
using ::fastbdf::MatrixView;
using ::fastbdf::PhysicalRange;
using ::fastbdf::PhysicalSample;
using ::fastbdf::Reader;
using ::fastbdf::RecordingInfo;
using ::fastbdf::SampleOutput;
using ::fastbdf::SampleRange;
using ::fastbdf::SampleTime;
using ::fastbdf::SignalSpec;
using ::fastbdf::TimeRange;
using ::fastbdf::Writer;
using ::fastbdf::WriterOptions;
}  // namespace fastbdf

export namespace fastbdf::bdf_status
{
using ::fastbdf::bdf_status::label;
using ::fastbdf::bdf_status::system_mask;
using ::fastbdf::bdf_status::trigger_mask;
}  // namespace fastbdf::bdf_status
