#include "http.hpp"

#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <exception>
#include <limits>
#include <memory>
#include <thread>

#ifdef _WIN32
#include <random>
#else
#include <unistd.h>
#endif

namespace cmr::detail {
namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {
void check(CURLcode result) {
    if (result != CURLE_OK)
        throw Error(ErrorCode::network, std::string("libcurl: ") + curl_easy_strerror(result));
}

struct CurlLibrary {
    CurlLibrary() { check(curl_global_init(CURL_GLOBAL_DEFAULT)); }
    ~CurlLibrary() { curl_global_cleanup(); }
};

std::string lower(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

bool controlChars(const std::string& value) {
    return std::any_of(value.begin(), value.end(), [](unsigned char ch) {
        return ch < 0x20 || ch == 0x7f;
    });
}

void validate(const Options& options) {
    if (controlChars(options.token) || controlChars(options.clientId))
        throw Error(ErrorCode::invalid_argument, "Invalid HTTP header characters");
    if (options.timeout.count() < 1 || options.timeout.count() > std::numeric_limits<long>::max())
        throw Error(ErrorCode::invalid_argument, "Timeout must be a positive number of seconds");
}
} // namespace

// Parse with the same library used to send the request. Redirect URLs are checked
// individually and never receive the caller's Authorization header.
bool authorize(const std::string& url, Destination destination, bool hasToken) {
    static const CurlLibrary curl;
    std::unique_ptr<CURLU, decltype(&curl_url_cleanup)> parsed(curl_url(), &curl_url_cleanup);
    if (!parsed) throw Error(ErrorCode::network, "Could not allocate URL parser");
    if (controlChars(url) || curl_url_set(parsed.get(), CURLUPART_URL, url.c_str(),
                                           CURLU_DISALLOW_USER) != CURLUE_OK)
        throw Error(ErrorCode::invalid_argument, "Invalid URL or embedded credentials");

    const auto part = [&](CURLUPart key) -> std::string {
        char* text = nullptr;
        if (curl_url_get(parsed.get(), key, &text, CURLU_DEFAULT_PORT) != CURLUE_OK)
            throw Error(ErrorCode::invalid_argument, "Incomplete URL");
        std::unique_ptr<char, decltype(&curl_free)> owned(text, &curl_free);
        return lower(text);
    };
    if (part(CURLUPART_SCHEME) != "https")
        throw Error(ErrorCode::invalid_argument, "Only HTTPS is supported");
    if (destination == Destination::graphql) {
        if (hasToken && url != "https://graphql.earthdata.nasa.gov/api")
            throw Error(ErrorCode::invalid_argument, "Use the NASA GraphQL endpoint with a token");
        return hasToken;
    }

    const std::string host = part(CURLUPART_HOST);
    const bool redirected = destination == Destination::redirect;
    const bool cdn = host.ends_with(".cloudfront.net") || host.ends_with(".amazonaws.com");
    if (part(CURLUPART_PORT) != "443" || !(host.ends_with(".nasa.gov") || (redirected && cdn)))
        throw Error(ErrorCode::invalid_argument, "Unsupported download host or port");
    return hasToken && !redirected &&
           (host.ends_with(".earthdata.nasa.gov") || host.ends_with(".earthdatacloud.nasa.gov"));
}

std::optional<std::chrono::milliseconds> retryDelay(unsigned attempt, unsigned retries,
                                                    long status, std::int64_t retryAfter) {
    if (attempt >= std::min(retries, 5u) || retryAfter > 30) return std::nullopt;
    switch (status) {
    case 0: // Transient network failure.
    case 408: case 429: case 500: case 502: case 503: case 504:
        return retryAfter > 0 ? std::chrono::milliseconds(retryAfter * 1000)
                              : 300ms * (1LL << attempt);
    default:
        return std::nullopt;
    }
}

StagingFile::StagingFile(const fs::path& target) {
    std::error_code ec;
    if (!target.has_filename() ||
        target.native().find(fs::path::value_type{}) != fs::path::string_type::npos)
        throw Error(ErrorCode::invalid_argument, "Expected a download filename");
    target_ = fs::absolute(target, ec);
    if (ec) throw Error(ErrorCode::io, "Cannot resolve destination path");
    const auto status = fs::symlink_status(target_, ec);
    if (status.type() != fs::file_type::not_found)
        throw Error(ErrorCode::io, ec ? "Cannot inspect destination" : "Destination already exists");

    // Exclusive creation in the same directory avoids following symlinks and
    // permits atomic publication using a hard link, even if another writer races.
#ifdef _WIN32
    temporary_ = target_.parent_path() / (".cmr-" + std::to_string(std::random_device{}()) + ".part");
    file_ = _wfopen(temporary_.c_str(), L"wbx");
#else
    std::string name = (target_.parent_path() / ".cmr-XXXXXX").string();
    const int fd = ::mkstemp(name.data());
    if (fd >= 0) {
        file_ = ::fdopen(fd, "wb");
        if (!file_) {
            ::close(fd);
            ::unlink(name.c_str());
        }
        temporary_ = std::move(name);
    }
#endif
    if (!file_) throw Error(ErrorCode::io, "Cannot create temporary file in destination directory");
}

StagingFile::~StagingFile() {
    if (file_) std::fclose(file_);
    std::error_code ignored;
    fs::remove(temporary_, ignored);
}

void StagingFile::commit() {
    if (!file_) throw Error(ErrorCode::io, "Staging file is already closed");
    if (std::fclose(std::exchange(file_, nullptr)) != 0)
        throw Error(ErrorCode::io, "Cannot flush download to disk");
    std::error_code ec;
    fs::create_hard_link(temporary_, target_, ec);
    if (ec) throw Error(ErrorCode::io, "Cannot publish download: " + ec.message());
}

namespace {
struct Transfer {
    std::string body;
    std::FILE* file = nullptr;
    const Progress* progress = nullptr;
    std::exception_ptr exception;

    static std::size_t write(char* data, std::size_t, std::size_t bytes, void* context) noexcept {
        auto& self = *static_cast<Transfer*>(context);
        if (self.file) return std::fwrite(data, 1, bytes, self.file);
        try {
            if (self.body.size() + bytes > 32u * 1024u * 1024u)
                throw Error(ErrorCode::network, "GraphQL response exceeded 32 MiB. Reduce page size.");
            self.body.append(data, bytes);
            return bytes;
        } catch (...) {
            self.exception = std::current_exception();
            return 0;
        }
    }

    static int report(void* context, curl_off_t total, curl_off_t received,
                      curl_off_t, curl_off_t) noexcept {
        auto& self = *static_cast<Transfer*>(context);
        try {
            const auto bytes = [](curl_off_t n) {
                return n > 0 ? static_cast<std::uint64_t>(n) : std::uint64_t{0};
            };
            return (*self.progress)(bytes(received), bytes(total)) ? 0 : 1;
        } catch (...) {
            self.exception = std::current_exception();
            return 1;
        }
    }
};

bool transient(CURLcode code) {
    return code == CURLE_COULDNT_RESOLVE_HOST || code == CURLE_COULDNT_CONNECT ||
           code == CURLE_OPERATION_TIMEDOUT || code == CURLE_SEND_ERROR ||
           code == CURLE_RECV_ERROR || code == CURLE_GOT_NOTHING || code == CURLE_PARTIAL_FILE;
}

struct Result {
    long status = 0;
    std::string redirect, contentType;
    std::optional<std::chrono::milliseconds> delay;
};

Result perform(const Options& options, const std::string& url, Destination destination,
               const std::string* payload, Transfer& transfer, unsigned attempt) {
    const bool sendToken = authorize(url, destination, !options.token.empty());
    std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(nullptr, &curl_slist_free_all);
    const auto add = [&](const std::string& line) {
        auto* list = curl_slist_append(headers.get(), line.c_str());
        if (!list) throw Error(ErrorCode::network, "Cannot allocate headers");
        headers.release();
        headers.reset(list);
    };
    if (payload) {
        add("Content-Type: application/json");
        add("Accept: application/json");
        if (!options.clientId.empty()) add("Client-Id: " + options.clientId);
    }
    if (sendToken) add("Authorization: Bearer " + options.token);

    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> handle(curl_easy_init(), &curl_easy_cleanup);
    CURL* h = handle.get();
    if (!h) throw Error(ErrorCode::network, "Cannot allocate HTTP handle");
    const auto set = [h](CURLoption key, auto value) { check(curl_easy_setopt(h, key, value)); };
    set(CURLOPT_NOSIGNAL, 1L);
    set(CURLOPT_TIMEOUT, static_cast<long>(options.timeout.count()));
    set(CURLOPT_URL, url.c_str());
    set(CURLOPT_USERAGENT, "cmr-cpp");
    set(CURLOPT_HTTPHEADER, headers.get());
    set(CURLOPT_WRITEFUNCTION, &Transfer::write);
    set(CURLOPT_WRITEDATA, &transfer);
    if (payload) {
        set(CURLOPT_ACCEPT_ENCODING, "");
        set(CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(payload->size()));
        set(CURLOPT_POSTFIELDS, payload->c_str());
    }
    if (transfer.progress && *transfer.progress) {
        set(CURLOPT_XFERINFOFUNCTION, &Transfer::report);
        set(CURLOPT_XFERINFODATA, &transfer);
        set(CURLOPT_NOPROGRESS, 0L);
    }

    const auto code = curl_easy_perform(h);
    if (transfer.exception) std::rethrow_exception(transfer.exception);
    if (code == CURLE_ABORTED_BY_CALLBACK)
        throw Error(ErrorCode::cancelled, "Download cancelled");
    if (transfer.file && (code == CURLE_WRITE_ERROR || std::ferror(transfer.file)))
        throw Error(ErrorCode::io, "Cannot write download to disk");

    Result result;
    curl_off_t retryAfter = 0;
    check(curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &result.status));
    check(curl_easy_getinfo(h, CURLINFO_RETRY_AFTER, &retryAfter));
    result.delay = retryDelay(attempt, options.retries, transient(code) ? 0 : result.status, retryAfter);
    if (transient(code) && result.delay) return result;
    check(code);
    char* value = nullptr;
    check(curl_easy_getinfo(h, CURLINFO_REDIRECT_URL, &value));
    if (value) result.redirect = value;
    check(curl_easy_getinfo(h, CURLINFO_CONTENT_TYPE, &value));
    if (value) result.contentType = lower(value);
    return result;
}
} // namespace

Response post(const Options& options, const std::string& payload) {
    validate(options);
    for (unsigned attempt = 0; ; ++attempt) {
        Transfer transfer;
        auto response = perform(options, options.endpoint, Destination::graphql, &payload, transfer, attempt);
        if (!response.delay) return {response.status, std::move(transfer.body)};
        std::this_thread::sleep_for(*response.delay);
    }
}

void download(const Options& options, const std::string& url, const fs::path& target,
              const Progress& progress) {
    validate(options);
    auto current = url;
    unsigned redirects = 0, attempt = 0;
    for (;;) {
        StagingFile file(target);
        Transfer transfer;
        transfer.file = file.get();
        transfer.progress = &progress;
        auto kind = redirects ? Destination::redirect : Destination::asset;
        auto response = perform(options, current, kind, nullptr, transfer, attempt);
        if (response.delay) {
            ++attempt;
            std::this_thread::sleep_for(*response.delay);
            continue;
        }
        if (response.status >= 300 && response.status < 400 && !response.redirect.empty()) {
            if (++redirects > 6) throw Error(ErrorCode::http, "Too many redirects", response.status);
            current = std::move(response.redirect);
            continue;
        }
        if (response.status != 200)
            throw Error(ErrorCode::http, "Download returned HTTP " + std::to_string(response.status),
                        response.status);
        if (response.contentType.starts_with("text/html") ||
            response.contentType.starts_with("application/xhtml"))
            throw Error(ErrorCode::http, "Got an HTML page. Check Earthdata access.", response.status);
        file.commit();
        return;
    }
}
} // namespace cmr::detail
