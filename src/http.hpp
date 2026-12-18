#pragma once

#include <cmr/types.hpp>

#include <cstdio>

namespace cmr::detail {

Response post(const Options&, const std::string& payload);
void download(const Options&, const std::string& url, const std::filesystem::path& destination,
              const Progress&);

// Internal helpers, also exercised without credentials or network access in tests/http.cpp.
enum class Destination { graphql, asset, redirect };
bool authorize(const std::string& url, Destination destination, bool hasToken);
std::optional<std::chrono::milliseconds> retryDelay(unsigned attempt, unsigned retries,
                                                    long status, std::int64_t retryAfter);

class StagingFile {
public:
    explicit StagingFile(const std::filesystem::path& target);
    StagingFile(const StagingFile&) = delete;
    StagingFile& operator=(const StagingFile&) = delete;
    ~StagingFile();
    [[nodiscard]] std::FILE* get() const noexcept { return file_; }
    void commit();
private:
    std::filesystem::path target_, temporary_;
    std::FILE* file_ = nullptr;
};

} // namespace cmr::detail
