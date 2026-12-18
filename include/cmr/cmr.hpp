#pragma once

#include <cmr/types.hpp>
#include <concepts>
#include <future>
#include <iterator>
#include <memory>

namespace cmr {

namespace detail { struct ClientState; }

template<class T> class Search;

// Single-pass range. The first request happens at begin(), further pages on demand.
template<class T>
class Stream {
    struct State;
    std::shared_ptr<State> state_;
    friend class Search<T>;
    explicit Stream(Search<T> search);
public:
    class iterator {
        std::shared_ptr<State> state_;
        friend class Stream;
        explicit iterator(std::shared_ptr<State> state) : state_(std::move(state)) {}
    public:
        using iterator_concept = std::input_iterator_tag;
        using difference_type = std::ptrdiff_t;
        using value_type = T;
        iterator() = default;
        const T& operator*() const;
        const T* operator->() const { return &**this; }
        iterator& operator++();
        void operator++(int) { ++*this; }
        bool operator==(std::default_sentinel_t) const noexcept;
    };
    iterator begin();
    std::default_sentinel_t end() const noexcept { return {}; }
};

template<class T>
class Search {
    static_assert(std::same_as<T, Granule> || std::same_as<T, Collection>);
    friend class Client;
    friend class Stream<T>;
    explicit Search(std::shared_ptr<const detail::ClientState> state) : state_(std::move(state)) {}
    std::shared_ptr<const detail::ClientState> state_;
    std::string keyword_, id_, parent_, provider_, from_, to_;
    std::vector<std::string> datasets_, sort_;
    std::optional<Point> point_;
    std::optional<BoundingBox> box_;
    std::optional<double> maxCloud_;
    std::optional<std::size_t> limit_;
    std::size_t pageSize_ = 20;
    bool browseOnly_ = false;
public:
    Search& keyword(std::string value) requires std::same_as<T, Collection>;
    Search& collectionId(std::string value) requires std::same_as<T, Granule>;
    Search& maxCloudCover(double percent) requires std::same_as<T, Granule>;
    Search& browseOnly(bool enabled = true) requires std::same_as<T, Granule>;
    Search& conceptId(std::string value);
    Search& provider(std::string value);
    // Multiple calls add alternative dataset short names.
    Search& dataset(std::string shortName);
    Search& location(Point point);
    Search& location(double latitude, double longitude);
    Search& boundingBox(BoundingBox box);
    Search& boundingBox(double west, double south, double east, double north);
    // Inclusive UTC days, YYYY-MM-DD. A new point or box replaces the previous one.
    Search& between(std::string startDate, std::string endDate);
    Search& sortBy(std::string key);
    Search& limit(std::size_t total);
    Search& pageSize(std::size_t size);

    // page() makes one request. search() collects up to limit() or one page by default.
    // stream() walks all available pages unless limit() is set.
    [[nodiscard]] std::string requestBody(std::string cursor = {}) const;
    [[nodiscard]] Page<T> page(std::string cursor = {}) const;
    [[nodiscard]] std::vector<T> search() const;
    [[nodiscard]] std::future<std::vector<T>> searchAsync() const;
    [[nodiscard]] Stream<T> stream() const;
};

using CollectionSearch = Search<Collection>;
using GranuleSearch = Search<Granule>;

class Client {
    std::shared_ptr<const detail::ClientState> state_;
public:
    explicit Client(Options options = {});
    [[nodiscard]] CollectionSearch collections() const { return CollectionSearch(state_); }
    [[nodiscard]] GranuleSearch granules() const { return GranuleSearch(state_); }
    [[nodiscard]] std::optional<Collection> collection(std::string id) const;
    [[nodiscard]] std::optional<Granule> granule(std::string id) const;
    // Returns the JSON data object. GraphQL errors throw even on HTTP 200.
    [[nodiscard]] std::string query(std::string document, std::string variables = "{}") const;
    // Destination must not exist. Returning false from progress cancels the transfer.
    void download(const std::string& url, const std::filesystem::path& output,
                  const Progress& progress = {}) const;
    // Blocks until all jobs complete. Results preserve input order, including failures.
    [[nodiscard]] std::vector<DownloadResult> downloadAll(const std::vector<Download>& jobs,
                                                          unsigned workers = 3) const;
};

extern template class Search<Collection>;
extern template class Search<Granule>;
extern template class Stream<Collection>;
extern template class Stream<Granule>;

} // namespace cmr
