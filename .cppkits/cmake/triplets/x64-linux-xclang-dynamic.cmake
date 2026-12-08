include("${CMAKE_CURRENT_LIST_DIR}/x64-linux-xclang.cmake")
set(VCPKG_LIBRARY_LINKAGE dynamic)
list(APPEND VCPKG_ENV_PASSTHROUGH LINUX_SYSROOT)
set(VCPKG_CHAINLOAD_TOOLCHAIN_FILE "${CMAKE_CURRENT_LIST_DIR}/../toolchains/xclang-linux-platform.cmake")
