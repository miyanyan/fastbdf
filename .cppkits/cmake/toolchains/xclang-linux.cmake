# Set this in the chainloaded file so it also reaches every port configure.
set(CMAKE_SYSTEM_NAME Linux)
set(XCLANG_TARGET x86_64-unknown-linux-gnu)
include("$ENV{CPPKITS_XCLANG_TOOLCHAIN}")
