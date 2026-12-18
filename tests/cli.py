"""Offline smoke tests. Run with python3 tests/cli.py /path/to/cmr."""

import csv
import io
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
import time

binary = Path(sys.argv[1]).resolve()
env = dict(os.environ)
env.pop("EARTHDATA_TOKEN", None)
# Cache misses should fail locally rather than contacting NASA.
for key in ("https_proxy", "HTTPS_PROXY", "ALL_PROXY", "all_proxy"):
    env[key] = "http://127.0.0.1:1"
env["NO_PROXY"] = env["no_proxy"] = ""


def run(*args, ok=True):
    proc = subprocess.run(
        [str(binary), *args], env=env, text=True, capture_output=True, timeout=10
    )
    if (proc.returncode == 0) != ok:
        raise AssertionError((args, proc.returncode, proc.stdout, proc.stderr))
    if not ok:
        assert proc.returncode > 0 and proc.stderr, (args, proc)
        return proc.stderr
    return proc.stdout


def params(*args):
    return json.loads(run(*args, "--dry-run"))["variables"]["params"]


def seed(database, args, data):
    # Use the actual request key so this exercises the public CLI and SQLite path.
    request = run(*args, "--dry-run").strip()
    with sqlite3.connect(database) as db:
        db.execute(
            "CREATE TABLE IF NOT EXISTS cmr_pages (endpoint TEXT, request TEXT, "
            "saved INTEGER, body TEXT NOT NULL, PRIMARY KEY (endpoint, request)) WITHOUT ROWID"
        )
        db.execute(
            "INSERT INTO cmr_pages VALUES (?, ?, ?, ?)",
            ("https://graphql.earthdata.nasa.gov/api", request, int(time.time()), json.dumps(data)),
        )
    db.close()


assert "CMR++" in run("--version")
assert "scenes" in run("--help")
assert "--cloud-max" in run("scenes", "--help")
search = ["search", 'ocean "temperature"']
assert params(*search)["keyword"] == search[1]
scenes = ["scenes", "--lat", "0", "--lon", "-3.5", "--cloud-max", "0"]
p = params(*scenes, "--limit", "3", "--page-size", "2")
assert p["limit"] == 2 and set(p["shortName"]) == {"HLSL30", "HLSS30"}
assert [float(v) for v in p["point"][0].split(",")] == [-3.5, 0]
assert p["cloudCover"]["max"] == 0
p = params("scenes", "--bbox", "10,47,12,49", "--dataset", "ABC", "--dataset", "XYZ",
           "--browse-only", "--sort=-start_date", "--from", "2024-02-29", "--to", "2024-03-03")
assert p["shortName"] == ["ABC", "XYZ"] and p["sortKey"] == ["-start_date"]
assert p["browseOnly"] and "2024-02-29" in p["temporal"]
assert [float(v) for v in p["boundingBox"][0].split(",")] == [10, 47, 12, 49]
cid = "C2021957657-LPCLOUD"
p = params("scenes", "--collection-id", cid)
assert p["collectionConceptId"] == cid and "shortName" not in p
p = params("scenes", "--provider", "ASF")
assert p["provider"] == ["ASF"] and "shortName" not in p
p = params("search", "--dataset", "HLSL30,HLSS30", "temperature")
assert p["shortNames"] == ["HLSL30", "HLSS30"] and p["keyword"] == "temperature"
for invalid in (
    ["scenes", "--lat", "0"],
    ["scenes", "--cloud-max", "101"],
    ["scenes", "--from", "2025-02-29", "--to", "2025-03-01"],
    ["scenes", "--from", "2025-02-01"],
    ["scenes", "--collection-id", cid, "--dataset", "XYZ"],
    ["search", "--format", "xml"],
    ["search", "--page-size", "101"],
    ["search", "--limit", "-1"],
    ["download", "--id", "G1-TEST", "--list", "--index", "1"],
    ["download", "--id", "G1-TEST", "--index", "0"],
):
    run(*invalid, "--dry-run", ok=False)

with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "cmr.sqlite"
    cache = ["--cache", str(path)]
    env["EARTHDATA_TOKEN"] = "mock-token"
    assert "mock-token" not in run(*search, *cache, "--dry-run")
    assert not path.exists()
    del env["EARTHDATA_TOKEN"]

    name = 'Testing, "sea ice"\ncoverage'
    collection = {"conceptId": cid, "shortName": "HLSL30", "title": name, "granuleCount": 0}
    seed(path, search, {"collections": {"count": 1, "items": [collection]}})
    assert cid in run(*search, *cache)
    rows = list(csv.DictReader(io.StringIO(run(*search, *cache, "--format", "csv"))))
    assert len(rows) == 1 and rows[0]["title"] == name and rows[0]["granuleCount"] == "0"

    gid = "G3592272469-LPCLOUD"
    granule = {
        "conceptId": gid, "collectionConceptId": cid, "cloudCover": 0,
        "links": [{"rel": "http://esipfed.org/ns/fedsearch/1.1/data#",
                   "href": "https://data.lpdaac.earthdatacloud.nasa.gov/" + band}
                  for band in ("B02.tif", "B01.tif")],
    }
    data = {"granules": {"count": 1, "items": [granule]}}
    seed(path, scenes, data)
    scene = json.loads(run(*scenes, *cache, "--format", "json"))[0]
    assert scene["cloudCover"] == 0 and len(scene["dataUrls"]) == 2
    download = ["download", "--id", gid]
    seed(path, download, data)
    listing = run(*download, *cache, "--list")
    assert listing.index("B01.tif") < listing.index("B02.tif")
    assert "--index" in run(*download, *cache, ok=False)
    run(*download, *cache, "--index", "3", ok=False)
    run(*download, *cache, "--preview", ok=False)
