#include <cmr/cmr.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <iostream>
#include <limits>
#include <random>
#include <ranges>

namespace {
using namespace cmr;
using Json = nlohmann::json;
namespace fs = std::filesystem;
static_assert(std::ranges::input_range<Stream<Granule>>);
static_assert(!std::ranges::forward_range<Stream<Granule>>);

void check(bool yes, const char* message) {
    if (!yes) throw std::runtime_error(message);
}

template<class Fn>
void throws(ErrorCode expected, Fn run, long status = 0) {
    try { run(); }
    catch (const Error& e) {
        if (e.code() == expected && e.status() == status) return;
        throw;
    }
    throw std::runtime_error("Expected cmr::Error");
}

Json params(const std::string& payload) {
    return Json::parse(payload).at("variables").at("params");
}

Response collections(std::string id = "C1-TEST") {
    Json items = Json::array();
    if (!id.empty()) items.push_back({{"conceptId",id},{"title","Ice"},{"granuleCount",0}});
    Json page{{"count",items.size()},{"cursor",nullptr},{"items",items}};
    return {200, Json{{"data",{{"collections",page}}}}.dump()};
}

Response scenes(int first, int size, int count, std::string cursor) {
    Json items = Json::array();
    for (int i = first; i < first + size; ++i) {
        items.push_back({{"conceptId", "G" + std::to_string(i) + "-TEST"},
                         {"cloudCover", i == 0 ? Json(0.0) : Json(nullptr)},
                         {"timeStart","2025-01-02T03:04:05Z"}});
    }
    Json page{{"count",count},{"cursor",cursor},{"items",items}};
    return {200, Json{{"data",{{"granules",page}}}}.dump()};
}

void builders() {
    Client c;
    auto q = c.granules().location(-3, 10.1).dataset("A").dataset("B")
        .between("2024-02-29", "2024-02-29").maxCloudCover(0).browseOnly()
        .sortBy("cloud_cover").sortBy("-start_date").pageSize(3).limit(9);
    auto p = params(q.requestBody("next"));
    check(p.at("point") == Json::array({"10.1,-3"}), "CMR uses longitude first");
    check(p.at("shortName") == Json::array({"A","B"}), "Granule short names");
    check(p.at("temporal") == "2024-02-29T00:00:00Z,2024-02-29T23:59:59.999Z", "UTC day bounds");
    check(p.at("cloudCover").at("max") == 0 && p.at("browseOnly") == true, "Zero cloud limit");
    check(p.at("sortKey") == Json::array({"cloud_cover","-start_date"}), "Secondary sorting");
    check(p.at("limit") == 3 && p.at("cursor") == "next", "Cursor and page size");
    auto box = params(q.boundingBox({120, -40, -150, 40}).requestBody());
    check(!box.contains("point") && box.at("boundingBox")[0] == "120,-40,-150,40", "Box replaces point");
    auto named = c.collections().keyword("Ocean \"ice\"").dataset("A").provider("TEST").limit(2);
    auto search = params(named.requestBody());
    check(search.at("keyword") == "Ocean \"ice\"" && search.at("limit") == 2, "Escaping and cap");
    check(search.at("shortNames") == Json::array({"A"}) && search.at("provider") == "TEST", "Collections inputs");
    check(Json::parse(named.requestBody()).at("query").get<std::string>().find("Ocean") == std::string::npos, "Variables only");
    throws(ErrorCode::invalid_argument,[&]{ c.collections().between("2025-02-29","2025-03-01"); });
    throws(ErrorCode::invalid_argument,[&]{ c.collections().between("2024-06-01","2024-05-01"); });
    throws(ErrorCode::invalid_argument,[&]{ c.granules().location(0,181); });
    throws(ErrorCode::invalid_argument,[&]{ c.granules().location(std::numeric_limits<double>::quiet_NaN(),0); });
    throws(ErrorCode::invalid_argument,[&]{ c.granules().boundingBox(10,20,30,10); });
    throws(ErrorCode::invalid_argument,[&]{ c.granules().maxCloudCover(-1); });
    throws(ErrorCode::invalid_argument,[&]{ c.collections().pageSize(101); });
    throws(ErrorCode::invalid_argument,[&]{ c.collections().limit(0); });
    throws(ErrorCode::invalid_argument,[&]{ static_cast<void>(c.granules().requestBody()); });
}

void pagination() {
    int calls = 0;
    Options cfg;
    cfg.transport = [&](const std::string& payload) {
        const auto p = params(payload);
        check(p.at("limit") == 2, "Page size changed across requests");
        check(p.at("collectionConceptId") == "C1-TEST", "Query lost original filter");
        if (++calls == 1) {
            check(!p.contains("cursor"), "Unexpected initial cursor");
            return scenes(0, 2, 4, "A");
        }
        check(calls == 2 && p.at("cursor") == "A", "Extra or incorrectly paged request");
        return scenes(2, 2, 4, "B");
    };
    // Builders and streams own their state, even after the client goes out of scope.
    auto query = Client(cfg).granules().collectionId("C1-TEST").pageSize(2);
    auto stream = query.stream();
    check(calls == 0, "Stream requested too early");
    auto it = stream.begin();
    check(it->cloudCover() == 0 && it->date() == "2025-01-02", "Zero and date");
    ++it;
    check(calls == 1 && !it->cloudCover(), "Null cloud cover or eager request");
    ++it;
    check(calls == 2 && it->id() == "G2-TEST", "Failed to fetch next page");
    ++it;
    ++it;
    check(it == stream.end() && calls == 2, "Ignored count on final page");
    calls = 0;
    check(query.search().size() == 2 && calls == 1, "Eager default should return one page");
    calls = 0;
    check(query.limit(3).searchAsync().get().size() == 3 && calls == 2, "Asynchronous total cap");
    cfg.transport = [](auto&) { return scenes(0,1,100,"again"); };
    throws(ErrorCode::pagination, [&] { static_cast<void>(Client(cfg).granules().provider("TEST").limit(6).search()); });
    cfg.transport = [](auto&) { return scenes(0,2,4,"same"); };
    throws(ErrorCode::pagination, [&] {
        static_cast<void>(Client(cfg).granules().provider("TEST").pageSize(2).limit(4).search());
    });
    cfg.transport = [](auto&) { return scenes(0,0,9,"ignored"); };
    check(Client(cfg).granules().dataset("A").limit(10).search().empty(), "Empty page must end stream");
}

void encoding() {
    Options config;
    config.transport = [](const std::string& payload) {
        check(params(payload).at("conceptId")[0] == "G1-TEST", "ID input");
        return Response{200, R"({"data":{"granules":{"items":[{"conceptId":"G1-TEST","links":[
          {"rel":"urn/x/browse#","href":"s3://bucket/key"},
          {"rel":"urn/x/browse#","href":"https://example.nasa.gov/test.jpg","inherited":null},
          {"rel":"urn/x/data#","href":"https://example.nasa.gov/band.tif"},
          {"rel":"urn/x/data#","href":"https://example.nasa.gov/band.tif"},
          {"rel":"urn/x/data#","href":"https://example.nasa.gov/parent","inherited":true},
          {"rel":"urn/x/metadata#","href":"https://example.nasa.gov/info"}
        ]}]}}})"};
    };
    auto item = Client(config).granule("G1-TEST");
    check(item && item->previewUrl() == "https://example.nasa.gov/test.jpg", "Preview link");
    check(item->dataUrls == std::vector<std::string>{"https://example.nasa.gov/band.tif"}, "File selection");
    config.transport = [](const std::string&) { return collections(""); };
    check(!Client(config).collection("C42-TEST"), "Missing collection should be nullopt");
    config.transport = [](const std::string& body) {
        check(Json::parse(body).at("variables").at("n") == 2, "Raw operation variables");
        return Response{200, R"({"data":{"x":2}})"};
    };
    check(Client(config).query("query Q($n: Int!) {x(n:$n)}", R"({"n":2})") == R"({"x":2})", "Raw data field");
}

void errors() {
    Options cfg;
    Response response;
    cfg.transport = [&](auto&) {return response;};
    Client c(cfg);
    auto run = [&] {static_cast<void>(c.collections().search());};
    response = {200, R"({"data":null,"errors":[{"message":"CMR unavailable"}]})"};
    throws(ErrorCode::graphql,run,200);
    response.status = 400;
    throws(ErrorCode::http,run,400);
    response = {401, "<html>"};
    throws(ErrorCode::http,run,401);
    response = {200, "bad json"};
    throws(ErrorCode::parse,run,200);
    response = {200, R"({"data":{"collections":{"items":[{}]}}})"};
    throws(ErrorCode::parse,run);
    response = {200, R"({"data":{"collections":{"items":null}}})"};
    throws(ErrorCode::parse,run);
    throws(ErrorCode::invalid_argument, [&]{static_cast<void>(c.query("{x}","[]"));});
    throws(ErrorCode::invalid_argument, [&]{static_cast<void>(c.query("mutation Example {x}"));});
}

void cacheAndBatch() {
    const auto dir = fs::temp_directory_path() / ("cmr-sdk-" + std::to_string(std::random_device{}()));
    check(fs::create_directory(dir), "Test directory creation");
    int calls = 0;
    Options cfg;
    cfg.cachePath = dir/"cache.sqlite";
    cfg.transport = [&](auto&) {++calls; return collections();};
    auto first = Client(cfg).collection("C1-TEST");
    auto second = Client(cfg).collection("C1-TEST");
    check(first && second && first->granuleCount == 0 && calls == 1, "SQLite cache miss or lost count");
    static_cast<void>(Client(cfg).collections().keyword("other").search());
    check(calls == 2, "Cache collision");
    cfg.token = "unit-test";
    static_cast<void>(Client(cfg).collection("C1-TEST"));
    check(calls == 3, "Authenticated request used public cache");
    auto failures = Client(cfg).downloadAll({{"http://invalid",dir/"bad",{}},{"file:///bad",dir/"bad2",{}}},2);
    check(failures.size() == 2 && !failures[0].ok() && !failures[1].ok(), "Batch error handling");
    check(failures[0].error->code() == ErrorCode::invalid_argument, "Wrong failure type");
    throws(ErrorCode::invalid_argument,[&] { static_cast<void>(Client().downloadAll({},0)); });
    fs::remove(cfg.cachePath);
    check(fs::is_empty(dir), "Unexpected file left behind");
    fs::remove(dir);
}
} // namespace

int main() try {
    builders();
    pagination();
    encoding();
    errors();
    cacheAndBatch();
    std::cout << "Query building, range, parsing, errors, cache and batch checks passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
