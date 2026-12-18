#include "../src/http.hpp"

#include <fstream>
#include <iostream>
#include <random>

namespace {
namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace cmr;
using namespace cmr::detail;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template <class Function>
void expectError(ErrorCode expected, Function run) {
    try {
        run();
    } catch (const Error& e) {
        if (e.code() == expected) return;
        throw;
    }
    throw std::runtime_error("Expected request to fail");
}

void urls() {
    using enum Destination;
    require(authorize(Options{}.endpoint, graphql, true), "NASA token rejected");
    require(!authorize("https://example.org/api", graphql, false), "Unexpected token");
    expectError(ErrorCode::invalid_argument, [] { authorize("https://example.org/api", graphql, true); });
    const auto host = "https://data.lpdaac.earthdatacloud.nasa.gov/file";
    require(authorize(host, asset, true), "Earthdata cloud token rejected");
    require(!authorize(host, redirect, true), "Token forwarded on redirect");
    require(!authorize("https://assets.nasa.gov/file", asset, true), "Unrelated NASA site got a token");
    require(!authorize("https://example.cloudfront.net/file", redirect, true), "CDN got a token");
    for (const auto* invalid : {"file:///test", "http://data.earthdata.nasa.gov/file",
                                "https://example.cloudfront.net/file", "https://nasa.gov.invalid",
                                "https://x.earthdata.nasa.gov:8888/", "https://user@x.nasa.gov/"}) {
        expectError(ErrorCode::invalid_argument, [&] { authorize(invalid, asset, false); });
    }
    expectError(ErrorCode::invalid_argument, [] { authorize("https://example.org", redirect, true); });
    Options options;
    options.clientId = "bad\r\nheader";
    expectError(ErrorCode::invalid_argument, [&] { post(options, "{}"); });
    options.clientId.clear();
    options.token = std::string("abc\0xyz", 7);
    expectError(ErrorCode::invalid_argument, [&] { post(options, "{}"); });
}

void retries() {
    require(retryDelay(0, 2, 503, 0) == 300ms, "First retry delay");
    require(retryDelay(1, 2, 0, 0) == 600ms, "Network retry delay");
    require(retryDelay(1, 2, 429, 4) == 4s, "Ignored Retry-After");
    require(!retryDelay(0, 2, 429, 60), "Should not retry earlier than requested");
    require(!retryDelay(0, 2, 404, 0), "Permanent failure retried");
    require(!retryDelay(5, 80, 503, 0), "Exceeded retry cap");
    require(!retryDelay(0, 0, 503, 0), "Retries disabled");
}

void staging() {
    const auto dir = fs::temp_directory_path() / ("cmr-http-" + std::to_string(std::random_device{}()));
    require(fs::create_directory(dir), "Could not create temporary directory");
    const auto target = dir / "scene.jpg";
    {
        StagingFile interrupted(target);
        std::fputs("partial", interrupted.get());
        require(!fs::exists(target), "Partial file visible");
    }
    require(fs::is_empty(dir), "Abandoned staging file leaked");
    expectError(ErrorCode::invalid_argument, [&] { download({}, "file:///test", target, {}); });
    require(fs::is_empty(dir), "Rejected transfer left a file");
    {
        StagingFile first(target), second(target);
        std::fputs("first", first.get());
        std::fputs("second", second.get());
        first.commit();
        expectError(ErrorCode::io, [&] { second.commit(); });
    }
    expectError(ErrorCode::io, [&] { StagingFile existing(target); });
    std::string contents;
    std::ifstream(target) >> contents;
    require(contents == "first", "Overwrote previous download");
    fs::remove(target);
    require(fs::is_empty(dir), "Temporary files remain");
    fs::remove(dir);
}
} // namespace

int main() try {
    urls();
    retries();
    staging();
    std::cout << "HTTP policy, retries and atomic file publication passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
