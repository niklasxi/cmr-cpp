#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace cmr {

enum class ErrorCode { invalid_argument, network, http, graphql, parse, pagination, io, cancelled };

class Error : public std::runtime_error {
public:
    Error(ErrorCode code, const std::string& message, long status = 0)
        : std::runtime_error(message), code_(code), status_(status) {}
    [[nodiscard]] ErrorCode code() const noexcept { return code_; }
    [[nodiscard]] long status() const noexcept { return status_; }
private:
    ErrorCode code_;
    long status_;
};

struct Response {
    long status;
    std::string body;
};

// A custom transport receives the serialized POST body, never the client's token.
using Transport = std::function<Response(const std::string&)>;
using Progress = std::function<bool(std::uint64_t received, std::uint64_t total)>;

struct Options {
    std::string endpoint = "https://graphql.earthdata.nasa.gov/api";
    std::string clientId = "cmr-cpp";
    std::string token;
    std::chrono::seconds timeout{60};
    unsigned retries = 2;
    std::filesystem::path cachePath;
    std::chrono::seconds cacheTtl{900};
    Transport transport;
};

struct Point { double latitude, longitude; };
struct BoundingBox { double west, south, east, north; };

struct Download {
    std::string url;
    std::filesystem::path destination;
    Progress progress;
};

struct DownloadResult {
    std::optional<Error> error;
    [[nodiscard]] bool ok() const noexcept { return !error; }
};

struct Collection {
    std::string conceptId, title, shortName, version, provider;
    std::optional<std::int64_t> granuleCount;
    [[nodiscard]] const std::string& id() const noexcept { return conceptId; }
};

struct Granule {
    std::string conceptId, collectionConceptId, granuleUr, timeStart, timeEnd;
    std::optional<double> cloud;
    std::vector<std::string> previewUrls, dataUrls;
    [[nodiscard]] const std::string& id() const noexcept { return conceptId; }
    [[nodiscard]] std::string date() const { return timeStart.substr(0, 10); }
    [[nodiscard]] std::optional<double> cloudCover() const noexcept { return cloud; }
    [[nodiscard]] std::optional<std::string> previewUrl() const {
        if (previewUrls.empty()) return std::nullopt;
        return previewUrls.front();
    }
};

template<class T>
struct Page {
    std::vector<T> items;
    std::optional<std::int64_t> count;
    std::optional<std::string> cursor;
};

} // namespace cmr
