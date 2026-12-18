#include "internal.hpp"

#include <sqlite3.h>
#include <memory>

namespace cmr::detail {
namespace {

using Database = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

void check(sqlite3* db, int result) {
    if (result != SQLITE_OK && result != SQLITE_DONE && result != SQLITE_ROW)
        throw Error(ErrorCode::io, std::string("SQLite cache: ") +
                    (db ? sqlite3_errmsg(db) : sqlite3_errstr(result)));
}

Database open(const std::filesystem::path& file) {
    const auto path = file.u8string();
    sqlite3* raw = nullptr;
    int rc = sqlite3_open_v2(reinterpret_cast<const char*>(path.c_str()), &raw,
                            SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
    Database db(raw, sqlite3_close);
    check(raw, rc);
    check(raw, sqlite3_busy_timeout(raw, 3000));
    check(raw, sqlite3_exec(raw,
        "CREATE TABLE IF NOT EXISTS cmr_pages ("
        "endpoint TEXT, request TEXT, saved INTEGER, body TEXT NOT NULL,"
        "PRIMARY KEY (endpoint, request)) WITHOUT ROWID", nullptr, nullptr, nullptr));
    return db;
}

void bindText(sqlite3_stmt* st, int index, const std::string& text) {
    check(sqlite3_db_handle(st), sqlite3_bind_text64(st, index, text.data(), text.size(),
                                                      SQLITE_TRANSIENT, SQLITE_UTF8));
}

Statement prepare(sqlite3* db, const char* sql) {
    sqlite3_stmt* raw = nullptr;
    check(db, sqlite3_prepare_v2(db, sql, -1, &raw, nullptr));
    return {raw, sqlite3_finalize};
}

std::int64_t now() {
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

} // namespace

std::optional<std::string> cached(const Options& cfg, const std::string& payload) {
    auto db = open(cfg.cachePath);
    auto st = prepare(db.get(), "SELECT body FROM cmr_pages WHERE endpoint=? AND request=? AND saved>?");
    bindText(st.get(), 1, cfg.endpoint);
    bindText(st.get(), 2, payload);
    check(db.get(), sqlite3_bind_int64(st.get(), 3, now() - cfg.cacheTtl.count()));
    int rc = sqlite3_step(st.get());
    check(db.get(), rc);
    if (rc == SQLITE_DONE) return std::nullopt;
    const auto* text = sqlite3_column_text(st.get(), 0);
    if (!text) throw Error(ErrorCode::io, "SQLite cache: unreadable entry");
    const int size = sqlite3_column_bytes(st.get(), 0);
    return std::string(reinterpret_cast<const char*>(text), static_cast<std::size_t>(size));
}

void store(const Options& cfg, const std::string& payload, const std::string& body) {
    auto db = open(cfg.cachePath);
    auto prune = prepare(db.get(), "DELETE FROM cmr_pages WHERE saved <= ?");
    check(db.get(), sqlite3_bind_int64(prune.get(), 1, now() - cfg.cacheTtl.count()));
    check(db.get(), sqlite3_step(prune.get()));
    auto st = prepare(db.get(), "INSERT OR REPLACE INTO cmr_pages(endpoint,request,saved,body) VALUES(?,?,?,?)");
    bindText(st.get(), 1, cfg.endpoint);
    bindText(st.get(), 2, payload);
    check(db.get(), sqlite3_bind_int64(st.get(), 3, now()));
    bindText(st.get(), 4, body);
    check(db.get(), sqlite3_step(st.get()));
}

} // namespace cmr::detail
