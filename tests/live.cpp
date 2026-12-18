// Explicitly opt in with -DCMR_LIVE_TESTS=ON. No token is read from the environment.
#include <cmr/cmr.hpp>
#include <fstream>
#include <iostream>
#include <random>
#include <set>

namespace {
namespace fs = std::filesystem;

struct Scratch {
    fs::path dir = fs::temp_directory_path() / ("cmr-live-" + std::to_string(std::random_device{}()));
    Scratch() {
        if (!fs::create_directory(dir)) throw std::runtime_error("Cannot create scratch directory");
    }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

void previews(const cmr::Client& nasa, const std::vector<cmr::Granule>& scenes) {
    Scratch files;
    std::vector<cmr::Download> jobs;
    for (const auto& scene : scenes)
        jobs.push_back({scene.previewUrl().value(), files.dir / (std::to_string(jobs.size()) + ".jpg"), {}});
    jobs.back().progress = [](auto, auto) { return false; };
    const auto results = nasa.downloadAll(jobs, 2);
    for (std::size_t i = 0; i + 1 < jobs.size(); ++i) {
        if (!results[i].ok()) throw *results[i].error;
        std::ifstream image(jobs[i].destination, std::ios::binary);
        if (image.get() != 0xff || image.get() != 0xd8) throw std::runtime_error("Expected a JPEG preview");
    }
    if (results.back().ok() || results.back().error->code() != cmr::ErrorCode::cancelled ||
        fs::exists(jobs.back().destination)) throw std::runtime_error("Failed to cancel a download");
}
} // namespace

int main() try {
    cmr::Client nasa;
    const auto collection = nasa.collection("C2021957657-LPCLOUD");
    if (!collection || collection->shortName != "HLSL30") throw std::runtime_error("Collection lookup failed");
    auto scenes = nasa.granules()
        .dataset("HLSL30").dataset("HLSS30")
        .location(48.14, 11.57)
        .between("2025-07-01", "2025-08-31")
        .browseOnly().maxCloudCover(10).sortBy("-start_date")
        .pageSize(2).limit(3).search();
    std::set<std::string> ids;
    for (const auto& scene : scenes) {
        ids.insert(scene.id());
        if (!scene.previewUrl() || scene.cloudCover().value_or(101) > 10)
            throw std::runtime_error("Scene did not match filters");
    }
    if (ids.size() != 3) throw std::runtime_error("Expected three different granules across two pages");
    const auto found = nasa.granule(scenes.front().id());
    if (!found || found->id() != scenes.front().id()) throw std::runtime_error("Granule lookup failed");
    previews(nasa, scenes);
    std::cout << "Public collection, paginated scenes, granule lookup, parallel previews and cancellation verified\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
