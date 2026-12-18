#include "internal.hpp"
#include "http.hpp"

#include <algorithm>
#include <atomic>

namespace cmr {
using detail::Json;

namespace {

std::string graphqlErrors(const Json& errors) {
    std::string text;
    if (errors.is_array()) {
        for (const auto& error : errors) {
            if (!error.is_object()) continue;
            const auto msg = error.find("message");
            if (msg == error.end() || !msg->is_string()) continue;
            if (!text.empty()) text += " | ";
            text += msg->get<std::string>();
        }
    }
    return text.empty() ? "GraphQL returned errors" : text;
}

Json unwrap(const Response& response) {
    auto doc = Json::parse(response.body, nullptr, false);
    const bool success = response.status >= 200 && response.status < 300;
    if (auto errors = doc.find("errors"); errors != doc.end() && !errors->empty()) {
        const auto message = graphqlErrors(*errors);
        if (!success) throw Error(ErrorCode::http, "HTTP " + std::to_string(response.status) +
                                  ": " + message, response.status);
        throw Error(ErrorCode::graphql, message, response.status);
    }
    if (!success) {
        throw Error(ErrorCode::http, "HTTP " + std::to_string(response.status) +
                    (response.status == 401 || response.status == 403
                        ? ". Check your Earthdata token and dataset access." : ""), response.status);
    }
    if (doc.is_discarded() || !doc.contains("data") || !doc["data"].is_object())
        throw Error(ErrorCode::parse, "Expected a GraphQL JSON object with a data field", response.status);
    return std::move(doc["data"]);
}

} // namespace

Json detail::ClientState::execute(const std::string& payload, bool custom) const {
    if (config.transport) return unwrap(config.transport(payload));
    if (custom) {
        auto once = config;
        once.retries = 0;
        return unwrap(post(once, payload));
    }
    return unwrap(post(config, payload));
}

Client::Client(Options options) {
    if (options.endpoint.empty() || options.timeout.count() <= 0 || options.retries > 5)
        throw Error(ErrorCode::invalid_argument, "Provide an endpoint, a positive timeout and 0 to 5 retries");
    if (!options.cachePath.empty() && (options.cacheTtl.count() <= 0 || options.cachePath == ":memory:"))
        throw Error(ErrorCode::invalid_argument, "Use a disk cache path and a positive cache lifetime");
    state_ = std::make_shared<detail::ClientState>(std::move(options));
}

std::optional<Collection> Client::collection(std::string id) const {
    auto values = collections().conceptId(std::move(id)).limit(1).search();
    if (values.empty()) return std::nullopt;
    return std::move(values.front());
}

std::optional<Granule> Client::granule(std::string id) const {
    auto values = granules().conceptId(std::move(id)).limit(1).search();
    if (values.empty()) return std::nullopt;
    return std::move(values.front());
}

std::string Client::query(std::string document, std::string variables) const {
    auto vars = Json::parse(variables, nullptr, false);
    if (!vars.is_object()) throw Error(ErrorCode::invalid_argument, "GraphQL variables must be a JSON object");
    const auto start = document.find_first_not_of(" \t\r\n");
    if (start == std::string::npos ||
        (document[start] != '{' && document.compare(start, 5, "query") != 0))
        throw Error(ErrorCode::invalid_argument, "Expected a GraphQL query starting with 'query' or '{'");
    try {
        auto payload = Json{{"query", document}, {"variables", std::move(vars)}}.dump();
        return state_->execute(payload, true).dump();
    } catch (const Json::exception& e) {
        throw Error(ErrorCode::invalid_argument, e.what());
    }
}

void Client::download(const std::string& url, const std::filesystem::path& output,
                      const Progress& progress) const {
    detail::download(state_->config, url, output, progress);
}

std::vector<DownloadResult> Client::downloadAll(const std::vector<Download>& jobs, unsigned workers) const {
    if (workers < 1 || workers > 8)
        throw Error(ErrorCode::invalid_argument, "Choose 1 to 8 download workers");

    std::vector<DownloadResult> results(jobs.size());
    std::atomic_size_t next = 0;
    std::vector<std::future<void>> tasks;
    const auto work = [&] {
        for (;;) {
            const auto index = next.fetch_add(1);
            if (index >= jobs.size()) break;
            const auto& job = jobs[index];
            try {
                download(job.url, job.destination, job.progress);
            } catch (const Error& e) {
                results[index].error = e;
            } catch (const std::exception& e) {
                results[index].error.emplace(ErrorCode::io, e.what());
            } catch (...) {
                results[index].error.emplace(ErrorCode::io, "Unknown download error");
            }
        }
    };
    for (std::size_t i = 0; i < std::min<std::size_t>(workers, jobs.size()); ++i)
        tasks.emplace_back(std::async(std::launch::async, work));
    for (auto& task : tasks) task.get();
    return results;
}

} // namespace cmr
