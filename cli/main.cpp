#include <cmr/cmr.hpp>

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <concepts>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using Json = nlohmann::json;

struct SearchArgs {
    std::string keyword, provider, collectionId, from, to;
    std::vector<std::string> datasets, sort;
    std::optional<double> lat, lon, cloud;
    std::vector<double> box;
    int limit = 10, pageSize = 20;
    std::string format = "table";
    bool browseOnly = false;
};

struct DownloadArgs {
    std::string id, output;
    bool preview = false, list = false;
    int index = 0;
};

void addFilters(CLI::App& cmd, SearchArgs& args) {
    cmd.add_option("--dataset", args.datasets, "Dataset short name, repeatable")
        ->delimiter(',')->expected(1)->allow_extra_args(false)->take_all();
    cmd.add_option("--provider", args.provider, "CMR provider ID");
    cmd.add_option("--sort", args.sort, "CMR sort key, repeatable (e.g. --sort=-start_date)")
        ->expected(1)->allow_extra_args(false)->take_all();
    auto* lat = cmd.add_option("--lat", args.lat, "Latitude in degrees");
    auto* lon = cmd.add_option("--lon", args.lon, "Longitude in degrees");
    lat->needs(lon);
    lon->needs(lat);
    cmd.add_option("--bbox", args.box, "Bounding box in west,south,east,north order")
        ->delimiter(',')->expected(4)->allow_extra_args(false)->excludes(lat)->excludes(lon);
    auto* from = cmd.add_option("--from", args.from, "First UTC day (YYYY-MM-DD)");
    auto* to = cmd.add_option("--to", args.to, "Last UTC day (YYYY-MM-DD)");
    from->needs(to);
    to->needs(from);
    cmd.add_option("-n,--limit", args.limit, "Maximum results")->check(CLI::PositiveNumber)
        ->capture_default_str();
    cmd.add_option("--page-size", args.pageSize, "Results per request")->check(CLI::Range(1, 100))
        ->capture_default_str();
    cmd.add_option("--format", args.format, "Output format")
        ->check(CLI::IsMember({"table", "json", "csv"}))->capture_default_str();
}

void addDownloadOptions(CLI::App& cmd, DownloadArgs& args) {
    cmd.add_option("--id", args.id, "Granule concept ID")->required();
    cmd.add_flag("--preview", args.preview, "Choose from preview images instead of data files");
    auto* list = cmd.add_flag("--list", args.list, "Show available files without downloading");
    cmd.add_option("--index", args.index, "File number from --list, starting at 1")
        ->check(CLI::PositiveNumber)->excludes(list);
    cmd.add_option("-o,--output", args.output, "Destination file (default uses the remote filename)")
        ->excludes(list);
}

// Keep multi-line titles and terminal escape sequences out of the text table.
std::string plain(std::string text) {
    for (char& ch : text) {
        if (static_cast<unsigned char>(ch) < 32 || ch == 127) ch = ' ';
    }
    return text;
}

std::string csvCell(std::string_view text) {
    if (text.find_first_of(",\"\n\r") == std::string_view::npos) return std::string(text);
    std::string quoted = "\"";
    for (char c : text) {
        if (c == '"') quoted += '"';
        quoted += c;
    }
    return quoted + '"';
}

Json record(const cmr::Collection& c) {
    return {{"conceptId", c.id()}, {"shortName", c.shortName}, {"version", c.version},
            {"provider", c.provider}, {"title", c.title},
            {"granuleCount", c.granuleCount ? Json(*c.granuleCount) : Json(nullptr)}};
}

Json record(const cmr::Granule& g) {
    return {{"conceptId", g.id()}, {"collectionConceptId", g.collectionConceptId},
            {"granuleUr", g.granuleUr}, {"timeStart", g.timeStart}, {"timeEnd", g.timeEnd},
            {"cloudCover", g.cloud ? Json(*g.cloud) : Json(nullptr)},
            {"previewUrls", g.previewUrls}, {"dataUrls", g.dataUrls}};
}

void csv(const cmr::Collection& c) {
    std::cout << csvCell(c.id()) << ',' << csvCell(c.shortName) << ',' << csvCell(c.version) << ','
              << csvCell(c.provider) << ',' << csvCell(c.title) << ',';
    if (c.granuleCount) std::cout << *c.granuleCount;
    std::cout << '\n';
}

void csv(const cmr::Granule& g) {
    std::cout << csvCell(g.id()) << ',' << csvCell(g.collectionConceptId) << ',' << csvCell(g.granuleUr)
              << ',' << csvCell(g.timeStart) << ',' << csvCell(g.timeEnd) << ',';
    if (g.cloud) std::cout << *g.cloud;
    std::cout << ',' << csvCell(g.previewUrl().value_or("")) << ',' << g.dataUrls.size() << '\n';
}

void collectionRow(std::string id, std::string name, std::string version, std::string title) {
    std::cout << std::left << std::setw(24) << plain(id) << "  " << std::setw(18) << plain(name)
              << "  " << std::setw(7) << plain(version) << "  " << plain(title) << '\n';
}

void sceneRow(std::string id, std::string date, std::string cloud, std::string preview,
              std::string name) {
    std::cout << std::left << std::setw(24) << plain(id) << "  " << std::setw(10) << plain(date)
              << "  " << std::setw(7) << cloud << "  " << std::setw(7) << preview << "  "
              << plain(name) << '\n';
}

template<class T>
void printResults(const std::vector<T>& rows, const std::string& format) {
    constexpr bool collections = std::same_as<T, cmr::Collection>;
    if (format == "json") {
        std::cout << '[';
        bool first = true;
        for (const auto& row : rows) {
            if (!first) std::cout << ',';
            std::cout << '\n' << record(row).dump();
            first = false;
        }
        std::cout << "\n]\n";
    } else if (format == "csv") {
        std::cout << (collections ? "conceptId,shortName,version,provider,title,granuleCount\n"
                                  : "conceptId,collectionConceptId,granuleUr,timeStart,timeEnd,cloudCover,previewUrl,dataFileCount\n");
        for (const auto& row : rows) csv(row);
    } else if (rows.empty()) {
        std::cout << "No matching " << (collections ? "collections" : "granules") << ".\n";
    } else if constexpr (collections) {
        collectionRow("COLLECTION ID", "SHORT NAME", "VERSION", "TITLE");
        for (const auto& c : rows) collectionRow(c.id(), c.shortName, c.version, c.title);
    } else {
        sceneRow("GRANULE ID", "UTC DATE", "CLOUD", "PREVIEW", "NAME");
        for (const auto& g : rows) {
            std::ostringstream cloud;
            if (g.cloud) cloud << *g.cloud << '%';
            else cloud << '-';
            sceneRow(g.id(), g.date(), cloud.str(), g.previewUrls.empty() ? "no" : "yes", g.granuleUr);
        }
    }
}

template<class T>
void runSearch(cmr::Search<T> query, const SearchArgs& args, bool dryRun) {
    if constexpr (std::same_as<T, cmr::Collection>) {
        if (!args.keyword.empty()) query.keyword(args.keyword);
    } else {
        if (!args.collectionId.empty()) query.collectionId(args.collectionId);
        else if (args.datasets.empty() && args.provider.empty()) query.dataset("HLSL30").dataset("HLSS30");
        if (args.cloud) query.maxCloudCover(*args.cloud);
        if (args.browseOnly) query.browseOnly();
    }
    for (const auto& dataset : args.datasets) query.dataset(dataset);
    for (const auto& key : args.sort) query.sortBy(key);
    if (!args.provider.empty()) query.provider(args.provider);
    if (args.lat && args.lon) query.location(*args.lat, *args.lon);
    if (!args.box.empty()) {
        const auto& b = args.box;
        if (b.size() != 4) throw std::invalid_argument("--bbox expects west,south,east,north");
        query.boundingBox(b[0], b[1], b[2], b[3]);
    }
    if (!args.from.empty() || !args.to.empty()) query.between(args.from, args.to);
    query.limit(static_cast<std::size_t>(args.limit)).pageSize(static_cast<std::size_t>(args.pageSize));
    if (dryRun) std::cout << query.requestBody() << '\n';
    else printResults(query.search(), args.format);
}

// The remote path never supplies a local directory, command, or query string.
std::string basenameOf(std::string_view url) {
    const auto path = url.substr(0, url.find_first_of("?#"));
    return std::string(path.substr(path.rfind('/') + 1));
}

void download(const cmr::Client& client, const DownloadArgs& args, bool dryRun) {
    if (dryRun) {
        std::cout << client.granules().conceptId(args.id).limit(1).requestBody() << '\n';
        return;
    }
    auto granule = client.granule(args.id);
    if (!granule) throw std::runtime_error("Granule not found: " + args.id);
    auto& urls = args.preview ? granule->previewUrls : granule->dataUrls;
    if (urls.empty()) {
        throw std::runtime_error(args.preview ? "No HTTPS preview is available."
                                              : "No HTTPS data files are available.");
    }

    // Give --list and --index stable numbering if NASA reorders the same links.
    std::sort(urls.begin(), urls.end());
    if (args.list || (urls.size() > 1 && args.index == 0)) {
        auto& stream = args.list ? std::cout : std::cerr;
        for (std::size_t i = 0; i < urls.size(); ++i)
            stream << std::setw(3) << i + 1 << "  " << plain(basenameOf(urls[i])) << '\n';
        if (args.list) return;
        throw std::invalid_argument("Multiple files available. Choose one with --index N.");
    }
    const auto number = static_cast<std::size_t>(args.index == 0 ? 1 : args.index);
    if (number > urls.size()) throw std::invalid_argument("File number out of range. See --list.");
    const auto& url = urls[number - 1];
    std::string output = args.output;
    if (output.empty()) {
        output = basenameOf(url);
        constexpr auto safe = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-";
        if (output.empty() || output.front() == '.' || output.front() == '-' ||
            output.find_first_not_of(safe) != std::string::npos) {
            throw std::invalid_argument("Choose a local filename with --output PATH.");
        }
    }
    client.download(url, output);
    std::cout << "Saved " << plain(output) << '\n';
}
} // namespace

int main(int argc, char** argv) {
    CLI::App app{"CMR++  |  Search NASA Earth science data with CMR-GraphQL", "cmr"};
    app.set_version_flag("--version", "CMR++ " CMR_VERSION);
    app.require_subcommand(1, 1);
    app.footer(R"(Examples
  cmr search "ocean temperature" --limit 5
  cmr scenes --lat 48.14 --lon 11.57 --cloud-max 10 --browse-only
  cmr download --id G3592272469-LPCLOUD --preview --output munich.jpg

Run cmr COMMAND --help for more options.
Set EARTHDATA_TOKEN for protected files.)");

    SearchArgs filters;
    auto* search = app.add_subcommand("search", "Find collections by keyword or filters");
    search->add_option("keyword", filters.keyword, "Search phrase, e.g. \"ocean temperature\"");
    addFilters(*search, filters);

    auto* scenes = app.add_subcommand("scenes", "Find granules (default datasets HLSL30 and HLSS30)");
    addFilters(*scenes, filters);
    scenes->add_option("--collection-id", filters.collectionId, "Parent collection concept ID")
        ->excludes(scenes->get_option("--dataset"));
    scenes->add_option("--cloud-max", filters.cloud, "Maximum cloud cover in percent");
    scenes->add_flag("--browse-only", filters.browseOnly, "Only granules with a browse image");

    DownloadArgs file;
    auto* fetch = app.add_subcommand("download", "List or download a granule's HTTPS files");
    addDownloadOptions(*fetch, file);

    bool dryRun = false;
    std::string cache;
    for (auto* cmd : {search, scenes, fetch}) {
        cmd->add_flag("--dry-run", dryRun, "Print the first GraphQL request without network access");
        cmd->add_option("--cache", cache, "SQLite cache for public metadata (15 minutes)");
    }

    if (argc == 1) {
        std::cout << app.help();
        return 0;
    }
    CLI11_PARSE(app, argc, argv);
    try {
        cmr::Options options;
        if (!dryRun) {
            if (const char* token = std::getenv("EARTHDATA_TOKEN")) options.token = token;
            options.cachePath = cache;
        }
        const cmr::Client client(std::move(options));
        if (*search) runSearch(client.collections(), filters, dryRun);
        else if (*scenes) runSearch(client.granules(), filters, dryRun);
        else download(client, file, dryRun);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "cmr: " << plain(e.what()) << '\n';
        return 1;
    }
}
