#pragma once

#include <cmr/cmr.hpp>
#include <nlohmann/json.hpp>

namespace cmr::detail {

using Json = nlohmann::json;

struct ClientState {
    Options config;
    Json execute(const std::string& payload, bool custom = false) const;
};

std::optional<std::string> cached(const Options&, const std::string& payload);
void store(const Options&, const std::string& payload, const std::string& body);

} // namespace cmr::detail
