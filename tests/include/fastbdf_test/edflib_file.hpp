#pragma once

#include <edflib.h>

namespace fastbdf_test
{
class EdflibFile
{
public:
    explicit EdflibFile(int handle)
        : handle_(handle)
    {
    }

    EdflibFile(const EdflibFile&) = delete;
    EdflibFile& operator=(const EdflibFile&) = delete;

    ~EdflibFile() { close(); }

    int close()
    {
        if (handle_ < 0) return 0;
        const int handle = handle_;
        handle_ = -1;
        return edfclose_file(handle);
    }

private:
    int handle_;
};
} // namespace fastbdf_test
