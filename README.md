# CMR++

**Find NASA Earth science data from C++20 or the terminal.**

CMR++ is an independent client for [NASA's CMR-GraphQL](https://github.com/nasa/cmr-graphql). Use it to find a dataset, narrow the results to a place and time, and download a preview or a selected data file. The library handles the GraphQL requests, pagination and JSON parsing. The `cmr` command also works on its own.

For example, a mapping app can show a gallery of low-cloud satellite images over Munich. A researcher can export the same observations to CSV, select dates and download specific bands for analysis in GIS software. CMR++ handles discovery and file transfer. Image processing and map display happen in the consuming app.

## Try it in Terminal

[Build the project](#build-from-source), then run these commands from the source folder.

```sh
# Find datasets (collections)
./build/cmr search "ocean temperature" --limit 5

# Find individual observations (granules)
./build/cmr scenes --lat 48.14 --lon 11.57 \
  --from 2025-07-01 --to 2025-08-31 --cloud-max 10 \
  --browse-only --sort cloud_cover --sort=-start_date --limit 10
```

Read the scene ID, date and reported cloud percentage in each row. A scene can cover a much larger area than the search point. Even low scene-wide cloud cover can hide a specific place.

```sh
# Save a public preview of one scene. Pick a fresh output filename.
./build/cmr download --id G3592272469-LPCLOUD --preview --output munich.jpg

# See which scientific files are available for the same observation
./build/cmr download --id G3592272469-LPCLOUD --list

# Export metadata for an area to a spreadsheet
./build/cmr scenes --bbox 11.4,48.0,11.8,48.3 --cloud-max 5 \
  --from 2025-07-01 --to 2025-08-31 --format csv > scenes.csv
```

`scenes` defaults to the [Harmonized Landsat and Sentinel-2](https://hls.gsfc.nasa.gov/) products `HLSL30` and `HLSS30`. To search another dataset, use `--collection-id` with an ID from `search`. Supply `--dataset` to filter by a short name. Use `--format json` for all available HTTPS file links or `--dry-run` to inspect the GraphQL request offline.

Some files require Earthdata Login. The CLI reads a raw token from `EARTHDATA_TOKEN`. See the [usage guide](docs/usage.md) for access limits, caching and download options.

## Use it in C++

```cpp
#include <cmr/cmr.hpp>
#include <iostream>

int main() try {
    cmr::Client nasa;
    auto scenes = nasa.granules()
        .dataset("HLSS30").dataset("HLSL30")
        .location(48.14, 11.57)
        .between("2025-07-01", "2025-08-31")
        .maxCloudCover(10).browseOnly()
        .sortBy("cloud_cover").limit(10);

    for (const auto& scene : scenes.stream()) {
        std::cout << scene.date() << "  " << scene.id() << '\n';
        if (auto url = scene.previewUrl()) std::cout << *url << '\n';
    }
} catch (const cmr::Error& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
```

See [the Munich example](examples/munich.cpp) for a paginated search, [discovery](examples/discover.cpp) for async results and the [usage guide](docs/usage.md) for the API.

## Build from source

Use CMake 3.21+, a C++20 compiler and standard library, libcurl 7.76+ with HTTPS support, and SQLite 3 development files. The [JSON and CLI headers](third_party/README.md) are bundled. Python 3 is optional for the CLI tests.

On macOS, use a recent Xcode Command Line Tools installation and CMake. On Ubuntu 24.04, the packages are `build-essential cmake libcurl4-openssl-dev libsqlite3-dev python3`.

```sh
git clone https://github.com/niklasxi/cmr-cpp.git
cd cmr-cpp
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
./build/cmr --help
```

The default tests work offline. To additionally exercise public NASA metadata, pagination and two small preview downloads, configure with `-DCMR_LIVE_TESTS=ON` and rebuild. Run `ctest --test-dir build -L network --output-on-failure` for that test alone.

## Link from another project

```sh
cmake --install build --prefix "$PWD/build/install"
cmake -S examples -B build/consumer -DCMAKE_PREFIX_PATH="$PWD/build/install"
cmake --build build/consumer --parallel
./build/consumer/munich
```

In your own `CMakeLists.txt`, link the exported target to your executable.

```cmake
find_package(cmr 0.1 CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE cmr::cmr)
```

Alternatively, add the source with `add_subdirectory(cmr-cpp)` and link the same target. In a subproject, the CLI, examples and tests default to off. Set `CMR_BUILD_CLI`, `CMR_BUILD_EXAMPLES` or `CMR_BUILD_TESTS` to override these defaults.

## Project scope

Version 0.1.0 provides typed collection and granule queries, raw GraphQL queries, optional local metadata caching and HTTPS downloads. It does not include a map viewer, raster analysis, automatic Earthdata sign-in or S3 access. This project is independent of NASA.
