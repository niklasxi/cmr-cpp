#include "internal.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <unordered_set>

namespace cmr {
using detail::Json;

namespace {

constexpr auto collectionsQuery = R"(query Collections($params: CollectionsInput!) {
  collections(params: $params) {
    count cursor
    items { conceptId shortName version provider title granuleCount }
  }
})";
constexpr auto granulesQuery = R"(query Granules($params: GranulesInput!) {
  granules(params: $params) {
    count cursor
    items { conceptId collectionConceptId granuleUr timeStart timeEnd cloudCover links }
  }
})";

void require(bool ok, const char* message) {
    if (!ok) throw Error(ErrorCode::invalid_argument, message);
}

std::string nonempty(std::string value) {
    require(value.find_first_not_of(" \t\r\n") != std::string::npos, "Empty query parameter");
    return value;
}

bool validDay(const std::string& value) {
    if (value.size() != 10 || value[4] != '-' || value[7] != '-') return false;
    auto digits = [&](std::size_t start, std::size_t length) {
        unsigned n = 0;
        const auto* first = value.data() + start;
        auto [end, ec] = std::from_chars(first, first + length, n);
        return (ec == std::errc{} && end == first + length) ? n : 0u;
    };
    using namespace std::chrono;
    auto y = digits(0, 4);
    return y != 0 && year_month_day{year(static_cast<int>(y)), month(digits(5, 2)), day(digits(8, 2))}.ok();
}

bool longitude(double x) { return x >= -180.0 && x <= 180.0; }
bool latitude(double y) { return y >= -90.0 && y <= 90.0; }

std::string decimal(double number) {
    char buf[64];
    auto [end, ec] = std::to_chars(buf, buf + sizeof(buf), number, std::chars_format::fixed, 10);
    require(ec == std::errc{}, "Invalid coordinate");
    while (end[-1] == '0') --end;
    if (end[-1] == '.') --end;
    return std::string(buf, end);
}

std::string text(const Json& item, const char* key) {
    auto field = item.find(key);
    if (field == item.end() || field->is_null()) return {};
    return field->get<std::string>();
}

std::optional<std::int64_t> countField(const Json& item, const char* key) {
    auto field = item.find(key);
    if (field == item.end() || field->is_null()) return {};
    if (!field->is_number_integer() || field->get<std::int64_t>() < 0)
        throw Error(ErrorCode::parse, std::string("Invalid count field: ") + key);
    return field->get<std::int64_t>();
}

void readLinks(Granule& granule, const Json& links) {
    if (links.is_null()) return;
    if (!links.is_array()) throw Error(ErrorCode::parse, "Expected an array of granule links");
    for (const auto& link : links) {
        if (!link.is_object() || (link.contains("inherited") && link.at("inherited") == true)) continue;
        auto url = text(link, "href");
        if (!url.starts_with("https://")) continue;
        const auto rel = text(link, "rel");
        if (!rel.ends_with("/browse#") && !rel.ends_with("/data#")) continue;
        auto& urls = rel.ends_with("/browse#") ? granule.previewUrls : granule.dataUrls;
        if (std::find(urls.begin(), urls.end(), url) == urls.end()) urls.push_back(std::move(url));
    }
}

template<class T>
Page<T> decode(const Json& data) {
    constexpr bool collections = std::same_as<T, Collection>;
    const char* root = collections ? "collections" : "granules";
    try {
        const auto& result = data.at(root);
        const auto& items = result.at("items");
        if (!items.is_array()) throw Error(ErrorCode::parse, "Expected an array of search results");
        Page<T> page;
        page.count = countField(result, "count");
        auto cursor = text(result, "cursor");
        if (!cursor.empty()) page.cursor = std::move(cursor);
        page.items.reserve(items.size());
        for (const auto& item : items) {
            T row;
            row.conceptId = text(item, "conceptId");
            if (row.conceptId.empty()) throw Error(ErrorCode::parse, "Missing conceptId in search result");
            if constexpr (collections) {
                row.title = text(item, "title");
                row.shortName = text(item, "shortName");
                row.version = text(item, "version");
                row.provider = text(item, "provider");
                row.granuleCount = countField(item, "granuleCount");
            } else {
                row.granuleUr = text(item, "granuleUr");
                row.collectionConceptId = text(item, "collectionConceptId");
                row.timeStart = text(item, "timeStart");
                row.timeEnd = text(item, "timeEnd");
                auto cloud = item.find("cloudCover");
                if (cloud != item.end() && !cloud->is_null()) row.cloud = cloud->get<double>();
                if (item.contains("links")) readLinks(row, item.at("links"));
            }
            page.items.push_back(std::move(row));
        }
        return page;
    } catch (const Json::exception& e) {
        throw Error(ErrorCode::parse, std::string("Invalid ") + root + " response: " + e.what());
    }
}

} // namespace

template<class T>
Search<T>& Search<T>::keyword(std::string value) requires std::same_as<T, Collection> {
    keyword_ = nonempty(std::move(value));
    return *this;
}

template<class T>
Search<T>& Search<T>::collectionId(std::string value) requires std::same_as<T, Granule> {
    parent_ = nonempty(std::move(value));
    return *this;
}

template<class T>
Search<T>& Search<T>::maxCloudCover(double percent) requires std::same_as<T, Granule> {
    require(percent >= 0 && percent <= 100, "Cloud cover must be between 0 and 100");
    maxCloud_ = percent;
    return *this;
}

template<class T>
Search<T>& Search<T>::browseOnly(bool enabled) requires std::same_as<T, Granule> {
    browseOnly_ = enabled;
    return *this;
}

template<class T>
Search<T>& Search<T>::conceptId(std::string value) {
    id_ = nonempty(std::move(value));
    return *this;
}

template<class T>
Search<T>& Search<T>::provider(std::string value) {
    provider_ = nonempty(std::move(value));
    return *this;
}

template<class T>
Search<T>& Search<T>::dataset(std::string shortName) {
    datasets_.push_back(nonempty(std::move(shortName)));
    return *this;
}

template<class T>
Search<T>& Search<T>::location(Point p) {
    require(latitude(p.latitude) && longitude(p.longitude), "Invalid latitude or longitude");
    point_ = p;
    box_.reset();
    return *this;
}

template<class T>
Search<T>& Search<T>::location(double lat, double lon) {
    return location(Point{lat, lon});
}

template<class T>
Search<T>& Search<T>::boundingBox(BoundingBox b) {
    require(longitude(b.west) && longitude(b.east) && latitude(b.south) && latitude(b.north) &&
            b.south < b.north && b.west != b.east, "Invalid bounding box (west, south, east, north)");
    box_ = b;
    point_.reset();
    return *this;
}

template<class T>
Search<T>& Search<T>::boundingBox(double west, double south, double east, double north) {
    return boundingBox(BoundingBox{west, south, east, north});
}

template<class T>
Search<T>& Search<T>::between(std::string from, std::string to) {
    require(validDay(from) && validDay(to) && from <= to,
            "Expected two valid UTC dates in YYYY-MM-DD order, start no later than end");
    from_ = std::move(from);
    to_ = std::move(to);
    return *this;
}

template<class T>
Search<T>& Search<T>::sortBy(std::string key) {
    sort_.push_back(nonempty(std::move(key)));
    return *this;
}

template<class T>
Search<T>& Search<T>::limit(std::size_t total) {
    require(total > 0, "Result limit must be positive");
    limit_ = total;
    return *this;
}

template<class T>
Search<T>& Search<T>::pageSize(std::size_t size) {
    require(size >= 1 && size <= 100, "Page size must be between 1 and 100");
    pageSize_ = size;
    return *this;
}

template<class T>
std::string Search<T>::requestBody(std::string cursor) const {
    const auto size = std::min(pageSize_, limit_.value_or(pageSize_));
    constexpr bool collections = std::same_as<T, Collection>;
    Json params{{"limit", size}};
    if (!id_.empty()) params["conceptId"] = {id_};
    if (!cursor.empty()) params["cursor"] = cursor;
    if (!sort_.empty()) params["sortKey"] = sort_;
    if (!from_.empty()) params["temporal"] = from_ + "T00:00:00Z," + to_ + "T23:59:59.999Z";
    if (point_) params["point"] = {decimal(point_->longitude) + "," + decimal(point_->latitude)};
    if (box_) params["boundingBox"] = {decimal(box_->west) + "," + decimal(box_->south) + "," +
                                      decimal(box_->east) + "," + decimal(box_->north)};
    if constexpr (collections) {
        params["includeGranuleCounts"] = true;
        if (!keyword_.empty()) params["keyword"] = keyword_;
        if (!provider_.empty()) params["provider"] = provider_;
        if (!datasets_.empty()) params["shortNames"] = datasets_;
    } else {
        require(!id_.empty() || !parent_.empty() || !provider_.empty() || !datasets_.empty(),
                "Scope a granule search with dataset(), collectionId(), conceptId() or provider()");
        params["linkTypes"] = {"browse", "data"};
        if (!provider_.empty()) params["provider"] = {provider_};
        if (!datasets_.empty()) params["shortName"] = datasets_;
        if (!parent_.empty()) params["collectionConceptId"] = parent_;
        if (browseOnly_) params["browseOnly"] = true;
        if (maxCloud_) params["cloudCover"] = {{"min", 0}, {"max", *maxCloud_}};
    }
    try {
        return Json{{"query", collections ? collectionsQuery : granulesQuery},
                    {"variables", {{"params", std::move(params)}}}}.dump();
    } catch (const Json::exception& e) {
        throw Error(ErrorCode::invalid_argument, e.what());
    }
}

template<class T>
Page<T> Search<T>::page(std::string cursor) const {
    const auto body = requestBody(std::move(cursor));
    const auto& config = state_->config;
    const bool cache = config.token.empty() && !config.cachePath.empty();
    if (cache) {
        if (auto hit = detail::cached(config, body)) {
            const auto data = Json::parse(*hit, nullptr, false);
            if (!data.is_discarded()) return decode<T>(data);
        }
    }
    const auto data = state_->execute(body);
    auto page = decode<T>(data);
    if (cache) detail::store(config, body, data.dump());
    return page;
}

// A cursor belongs to the entire query. Keep every parameter (including page
// size) fixed across requests. Apply the total cap locally on the last page.
template<class T>
struct Stream<T>::State {
    Search<T> search;
    Page<T> page;
    std::unordered_set<std::string> cursors;
    std::size_t offset = 0, consumed = 0;
    bool started = false, done = false;

    explicit State(Search<T> query) : search(std::move(query)) {}

    void load() {
        std::string cursor;
        if (started) {
            if (!page.cursor || (page.count && consumed >= static_cast<std::uint64_t>(*page.count))) {
                done = true;
                return;
            }
            cursor = std::move(*page.cursor);
        }
        try {
            page = search.page(std::move(cursor));
            // Reject a repeated page before exposing any of its rows, even at the limit.
            if (!page.items.empty() && page.cursor && !cursors.insert(*page.cursor).second)
                throw Error(ErrorCode::pagination, "CMR returned a repeated cursor");
        } catch (...) {
            done = true;
            throw;
        }
        offset = 0;
        started = true;
        done = page.items.empty();
    }

    void advance() {
        ++consumed;
        ++offset;
        if (search.limit_ && consumed >= *search.limit_) done = true;
        else if (offset >= page.items.size()) load();
    }
};

template<class T>
Stream<T>::Stream(Search<T> search) : state_(std::make_shared<State>(std::move(search))) {}

template<class T>
typename Stream<T>::iterator Stream<T>::begin() {
    if (!state_->started && !state_->done) state_->load();
    return iterator(state_);
}

template<class T>
const T& Stream<T>::iterator::operator*() const { return state_->page.items[state_->offset]; }

template<class T>
typename Stream<T>::iterator& Stream<T>::iterator::operator++() {
    state_->advance();
    return *this;
}

template<class T>
bool Stream<T>::iterator::operator==(std::default_sentinel_t) const noexcept {
    return !state_ || state_->done;
}

template<class T>
Stream<T> Search<T>::stream() const { return Stream<T>(*this); }

template<class T>
std::vector<T> Search<T>::search() const {
    // Default to a single page for an eager search of a potentially huge archive.
    if (!limit_) return page().items;
    std::vector<T> rows;
    for (const auto& item : stream()) rows.push_back(item);
    return rows;
}

template<class T>
std::future<std::vector<T>> Search<T>::searchAsync() const {
    return std::async(std::launch::async, [copy = *this] { return copy.search(); });
}

template class Search<Collection>;
template class Search<Granule>;
template class Stream<Collection>;
template class Stream<Granule>;

} // namespace cmr
