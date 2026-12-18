#include <cmr/cmr.hpp>
#include <iostream>

int main() try {
    cmr::Client nasa;
    auto scenes = nasa.granules()
        .dataset("HLSS30")
        .dataset("HLSL30")
        .location(48.14, 11.57)
        .between("2025-07-01", "2025-08-31")
        .maxCloudCover(10)
        .browseOnly()
        .sortBy("cloud_cover")
        .sortBy("-start_date")
        .pageSize(3)
        .limit(10);

    for (const auto& scene : scenes.stream()) {
        std::cout << scene.date() << "  " << scene.id();
        if (auto cloud = scene.cloudCover()) std::cout << "  " << *cloud << "% clouds";
        if (auto url = scene.previewUrl()) std::cout << "\n  " << *url;
        std::cout << '\n';
    }
} catch (const cmr::Error& e) {
    std::cerr << "Search failed: " << e.what() << '\n';
    return 1;
}
