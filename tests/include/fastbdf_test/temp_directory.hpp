#pragma once

#include <atomic>
#include <chrono>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace fastbdf_test
{
class TempDirectory
{
public:
    TempDirectory()
    {
        static std::atomic<unsigned long long> sequence{0};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned attempt = 0; attempt < 100; ++attempt) {
            directory_ = std::filesystem::temp_directory_path() /
                         ("fastbdf-test-" + std::to_string(stamp) + "-" + std::to_string(sequence.fetch_add(1)));
            if (std::filesystem::create_directory(directory_)) return;
        }
        throw std::runtime_error("temporary directory unavailable");
    }

    ~TempDirectory()
    {
        std::error_code ignored;
        std::filesystem::remove_all(directory_, ignored);
    }

    TempDirectory(const TempDirectory&) = delete;
    TempDirectory& operator=(const TempDirectory&) = delete;

    const std::filesystem::path& path() const { return directory_; }

private:
    std::filesystem::path directory_;
};
}  // namespace fastbdf_test
