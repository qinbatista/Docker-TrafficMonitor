#pragma once
#include <sqlite3.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <map>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace traffic {
using namespace std;
using Number = int64_t;
constexpr auto File = "/data/traffic.sqlite3";
constexpr Number DetailWindow = 3600;
constexpr Number MaxValue = 1LL << 50;

struct BadInput : runtime_error { using runtime_error::runtime_error; };
inline void check(bool ok, const char* reason) {
    if (!ok) throw BadInput(reason);
}
inline Number integer(string_view s, Number lo, Number hi) {
    Number v = 0;
    auto [p, ec] = from_chars(s.data(), s.data() + s.size(), v);
    check(ec == errc() && p == s.data() + s.size() && lo <= v && v <= hi, "invalid number");
    return v;
}
inline bool valid_interface(string_view name) {
    return !name.empty() && name.size() <= 31 &&
        name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") == string::npos;
}
struct Row {
    string iface;
    Number proto, port, rx, tx;
};
struct Frame {
    Number time, duration;
    vector<Row> rows;
};

inline Frame parse_frame(const string& body) {
    istringstream input(body);
    string ts, elapsed;
    check(bool(input >> ts >> elapsed), "missing sample");
    auto now = time(nullptr);
    Frame f{integer(ts, now - 600, now + 5), integer(elapsed, 1, 600000), {}};
    string name, proto, port, rx, tx;
    unordered_set<string> keys, interfaces;
    while (input >> name) {
        check(valid_interface(name) && bool(input >> proto >> port >> rx >> tx), "invalid sample");
        Row r{name, integer(proto,0,17), integer(port,0,65535),
              integer(rx,0,MaxValue), integer(tx,0,MaxValue)};
        check((r.proto == 0 && r.port == 0) || ((r.proto == 6 || r.proto == 17) && r.port),
              "invalid counter");
        if (!r.proto) interfaces.insert(name);
        check(f.rows.size() < 65536 && keys.insert(name + ":" + to_string(r.proto) + ":" +
               to_string(r.port)).second, "duplicate or excessive rows");
        f.rows.push_back(move(r));
    }
    check(!interfaces.empty(), "missing device counters");
    for (auto& r : f.rows) check(interfaces.contains(r.iface), "unknown interface");
    return f;
}

struct Database {
    sqlite3* db = nullptr;
    explicit Database(int flags) {
        if (sqlite3_open_v2(File, &db, flags | SQLITE_OPEN_NOMUTEX, nullptr) != SQLITE_OK) {
            sqlite3_close(db);
            throw runtime_error("could not open the mounted database");
        }
        sqlite3_busy_timeout(db, 2500);
    }
    Database(const Database&) = delete;
    ~Database() { sqlite3_close(db); }
    void exec(const char* sql) {
        if (sqlite3_exec(db, sql, nullptr, nullptr, nullptr) != SQLITE_OK)
            throw runtime_error(sqlite3_errmsg(db));
    }
};
struct Statement {
    sqlite3_stmt* ps = nullptr;
    Statement(Database& d, const string& sql) {
        if (sqlite3_prepare_v2(d.db, sql.c_str(), -1, &ps, nullptr) != SQLITE_OK)
            throw runtime_error(sqlite3_errmsg(d.db));
    }
    Statement(const Statement&) = delete;
    ~Statement() { sqlite3_finalize(ps); }
    void bind(int n, Number v) { sqlite3_bind_int64(ps,n,v); }
    void bind(int n, const string& s) { sqlite3_bind_text(ps,n,s.data(),int(s.size()),SQLITE_TRANSIENT); }
    Number get(int n) { return sqlite3_column_int64(ps,n); }
    string text(int n) { return reinterpret_cast<const char*>(sqlite3_column_text(ps,n)); }
    bool next() {
        int code = sqlite3_step(ps);
        if (code == SQLITE_ROW) return true;
        if (code != SQLITE_DONE) throw runtime_error(sqlite3_errmsg(sqlite3_db_handle(ps)));
        return false;
    }
    void write() { next(); sqlite3_reset(ps); }
    void add(Number t, const Row& r) {
        bind(1,t); bind(2,r.iface); bind(3,r.proto); bind(4,r.port);
        bind(5,r.rx); bind(6,r.tx); write();
    }
};

struct Status {
    Number first=0, last=0, ms=0, samples=0, gaps=0;
    bool fresh() const { return last > 0 && abs(time(nullptr) - last) <= 6; }
    string fields() const {
        return "\"first_at\":" + to_string(first) + ",\"last_at\":" + to_string(last) +
            ",\"interval_ms\":" + to_string(ms) + ",\"sample_count\":" + to_string(samples) +
            ",\"gaps\":" + to_string(gaps) + ",\"fresh\":" + (fresh() ? "true" : "false");
    }
};
inline Status status(Database& d) {
    Statement st(d,"SELECT start,last,ms,n,gaps FROM status WHERE id=1");
    if (!st.next()) return {};
    return {st.get(0),st.get(1),st.get(2),st.get(3),st.get(4)};
}

struct Store {
    Database writer{SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE};
    mutex lock;
    Store() {
        writer.exec("PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA temp_store=MEMORY;"
                    "PRAGMA trusted_schema=OFF; PRAGMA wal_autocheckpoint=512;"
                    "CREATE TABLE IF NOT EXISTS status(id INTEGER PRIMARY KEY,start,last,ms,n,gaps);");
        for (string name : {"seconds","minutes","totals"}) {
            string sql = "CREATE TABLE IF NOT EXISTS " + name +
                "(t INTEGER,iface TEXT,proto INTEGER,port INTEGER,rx INTEGER,tx INTEGER,"
                "PRIMARY KEY(t,proto,port,iface)) WITHOUT ROWID";
            writer.exec(sql.c_str());
        }
        writer.exec("CREATE INDEX IF NOT EXISTS by_port ON minutes(port,proto,t);"
                    "CREATE INDEX IF NOT EXISTS physical ON minutes(t,iface) WHERE proto=0;");
    }

    bool commit(const Frame& f) {
        lock_guard guard(lock);
        auto old = status(writer);
        if (f.time <= old.last) return false;
        writer.exec("BEGIN IMMEDIATE");
        try {
            const string values = " VALUES(?,?,?,?,?,?) ON CONFLICT(t,proto,port,iface) DO UPDATE SET "
                                  "rx=rx+excluded.rx,tx=tx+excluded.tx";
            Statement sec(writer,"INSERT INTO seconds VALUES(?,?,?,?,?,?)");
            Statement min(writer,"INSERT INTO minutes" + values);
            Statement total(writer,"INSERT INTO totals" + values);
            for (auto& r : f.rows) {
                sec.add(f.time,r);
                min.add(f.time/60*60,r);
                total.add(0,r);
            }
            if (old.last/60 != f.time/60) {
                Statement trim(writer,"DELETE FROM seconds WHERE t<?");
                trim.bind(1,f.time-DetailWindow);
                trim.write();
            }
            Statement update(writer,"INSERT OR REPLACE INTO status VALUES(1,?,?,?,?,?)");
            update.bind(1,old.first ? old.first : f.time); update.bind(2,f.time);
            update.bind(3,f.duration); update.bind(4,old.samples+1);
            update.bind(5,old.gaps + (old.last && f.time-old.last > 2));
            update.write();
            writer.exec("COMMIT");
        } catch (...) {
            sqlite3_exec(writer.db,"ROLLBACK",nullptr,nullptr,nullptr);
            throw;
        }
        return true;
    }
};
} // namespace traffic
