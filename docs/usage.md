# Using CMR++

[Quick start](../README.md) · [Client API](../include/cmr/cmr.hpp) · [Result types](../include/cmr/types.hpp)

## From a dataset to a file

A **collection** describes a dataset, such as a version of a satellite product. A **granule** is an individual observation or unit of data within that collection. One granule can have separate files for spectral bands, masks and previews. Each record has a concept ID. Use the collection ID to narrow a search and the granule ID to retrieve its files.

The examples below assume the directory containing `cmr` is on your `PATH`. You can also use `./build/cmr` or the full path to the executable.

```sh
cmr search --dataset HLSL30 --limit 3
cmr scenes --collection-id C2021957657-LPCLOUD \
  --lat 48.14 --lon 11.57 --from 2025-07-01 --to 2025-07-05 \
  --browse-only --cloud-max 0 --format json
cmr download --id G3592272469-LPCLOUD --preview --output munich.jpg
cmr download --id G3592272469-LPCLOUD --list
```

For science data, check `--list` first and then use `--index 1` to select the first file or another listed number. For multiple previews, use `--preview --list` and then `--preview --index N`. The CLI orders the URLs lexicographically. If no output name is given, it uses the remote filename when safe. Use an existing directory and a new filename.

### Search options

| CLI | C++ builder | Behavior |
| --- | --- | --- |
| `search "sea ice"` | `collections().keyword("sea ice")` | Full-text collection search |
| `scenes --collection-id ID` | `granules().collectionId(id)` | Granules of one collection |
| `--dataset NAME` | `.dataset(name)` | Repeat for alternative short names |
| `--provider NAME` | `.provider(name)` | Provider filter |
| `--lat LAT --lon LON` | `.location(lat, lon)` | Decimal degrees. CMR++ converts to the API's longitude-first encoding |
| `--bbox W,S,E,N` | `.boundingBox(w, s, e, n)` | Box in west, south, east, north order |
| `--from DATE --to DATE` | `.between(first, last)` | Both days included in UTC, using YYYY-MM-DD |
| `--cloud-max 10` | `.maxCloudCover(10)` | Granules with reported cloud percentage from 0 to 10 inclusive |
| `--browse-only` | `.browseOnly()` | Request granules with a browse image |
| `--sort=-start_date` | `.sortBy("-start_date")` | Repeat keys in priority order, prefix with `-` for descending |
| `--limit 50` | `.limit(50)` | Total result cap for search or streaming |
| `--page-size 10` | `.pageSize(10)` | 1–100 per request, default 20 |
| `--dry-run` | `.requestBody()` | Print or return the first POST body without contacting the service |

The CLI defaults to ten rows. `scenes` uses HLSL30 and HLSS30 when no dataset, parent collection or provider is given. The library requires an explicit scope for granules, including a granule ID for single-record lookups. Setting a point in C++ replaces a previous box and vice versa.

Use `--format table` for quick reading, `--format csv` for tabular data and `--format json` for a machine-readable array. Scene CSV includes the first preview URL and number of data files. JSON includes arrays of all extracted direct HTTPS browse and data links. Missing cloud values become blank cells in CSV and `null` in JSON. A zero is a measured value.

## C++ results and pagination

```cpp
cmr::Client nasa;
auto collection = nasa.collection("C2021957657-LPCLOUD");
auto scene = nasa.granule("G3592272469-LPCLOUD");
if (scene) {
    if (auto preview = scene->previewUrl()) nasa.download(*preview, "munich.jpg");
}
```

The single-record helpers return `std::optional`. Collection fields include title, version, short name, provider and optional granule count. Granules expose UTC timestamps, optional cloud cover, ID, parent collection ID, granule name and file URLs.

| Call | How much it reads |
| --- | --- |
| `query.page()` | One page, including optional `count` and `cursor` |
| `query.page(cursor)` | One page at the supplied cursor, with the original filters |
| `query.search()` | One page by default, or up to the explicit `limit` across pages |
| `query.searchAsync()` | Same result in a `std::future`. Call `.get()` to receive results or exceptions |
| `query.stream()` | Single-pass range that fetches pages on demand until the end or an explicit limit |

Use `.stream()` with a limit for large searches. It holds a page of records and tracks previously seen cursors. Copy any record you need before advancing. Copies of the stream share the same position. Start a fresh stream to iterate again.

CMR++ keeps page size and filters fixed, and stops when the count is met, the cursor disappears, or an empty page arrives. A final nonempty page can still include a cursor. When handling [NASA's cursors](https://graphql.earthdata.nasa.gov/docs/query-fields/cursor/) yourself, use the same search parameters for every request and track how many items you have seen.

## Access and caching

Public examples work anonymously. Some [Earthdata resources require authentication](https://graphql.earthdata.nasa.gov/docs/optional-headers/authentication/). The CLI reads `EARTHDATA_TOKEN` from its environment. Supply only the token value, without a `Bearer ` prefix. Keep it out of source, logs and shell history. The library uses explicit configuration.

```cpp
#include <cstdlib>
// Inside your application
cmr::Options options;
options.clientId = "my-earth-observer";
options.cachePath = "cmr.sqlite";
options.cacheTtl = std::chrono::minutes(15);
options.timeout = std::chrono::seconds(120);
options.retries = 2;
if (const char* token = std::getenv("EARTHDATA_TOKEN")) options.token = token;
cmr::Client nasa(options);
```

Caching is off by default. `--cache cmr.sqlite` enables it for 15 minutes. An anonymous typed query caches the request and decoded response per endpoint and page. The SQLite file can include locations, dates and URLs. Keep it private. Tokens, authenticated requests, custom GraphQL operations and file contents stay out of this cache. Expired records are pruned on writes.

The client sends a bearer token only to the production NASA GraphQL endpoint and initial file URLs on Earthdata or Earthdata Cloud subdomains. Redirects receive no token. The downloader accepts HTTPS URLs on NASA subdomains on port 443, with up to six redirects to NASA, Amazon Web Services or CloudFront subdomains. Some catalog entries link to other providers. Those URLs may appear in JSON, but the built-in downloader will decline them. Browser-based login flows, S3 and provider-specific agreements require separate handling.

## Parallel file transfers

```cpp
std::vector<cmr::Download> jobs;
for (const auto& scene : nasa.granules().dataset("HLSL30")
        .location(48.14, 11.57).between("2025-07-01", "2025-08-31")
        .browseOnly().limit(3).stream()) {
    if (auto url = scene.previewUrl()) {
        auto filename = "preview-" + std::to_string(jobs.size()) + ".jpg";
        jobs.push_back({*url, filename, {}});
    }
}
auto results = nasa.downloadAll(jobs, 2);
for (const auto& result : results) {
    if (!result.ok()) std::cerr << result.error->what() << '\n';
}
```

`downloadAll` waits for all jobs and returns one result per input in the same order. It defaults to three workers and accepts one through eight. The optional third field of `Download` is a progress callback taking received bytes and total bytes. The single-file `download` method accepts the same callback. Return `false` to cancel. A total of zero can mean unknown size, counters can restart on redirects or retries, and callbacks for separate jobs can run concurrently.

The client stages each transfer in the destination directory and creates a hard link on success. Use a filesystem that supports hard links. Existing files are preserved. Failed transfers start over when retried.

## Diagnostics and custom queries

`cmr::Error` exposes `code()`, `status()` and `what()`. GraphQL errors can be present in an HTTP 200 response. A zero status means that no HTTP status was attached. CLI failures go to standard error and return a nonzero exit code.

The default timeout is 60 seconds per HTTP transfer. Typed requests and downloads allow two retries by default, configurable from zero through five. Transient failures use backoff or a short server-provided retry delay. Reduce the page size if a metadata response exceeds 32 MiB.

For a field outside the typed API, pass a GraphQL query and a JSON object of variables. The result is a JSON string containing the `data` object. A custom query runs once with no automatic pagination.

```cpp
auto data = nasa.query(
    R"(query Find($params: CollectionsInput!) {
        collections(params: $params) { count items { conceptId title } }
    })",
    R"({"params":{"keyword":"sea ice","limit":2}})");
```

For offline tests, provide `Options::transport` with a function that takes the serialized request body and returns `cmr::Response{status, body}`. See the [test suite](../tests/client.cpp) and [NASA granule query reference](https://graphql.earthdata.nasa.gov/docs/queries/granules/).
