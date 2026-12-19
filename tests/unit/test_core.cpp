#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include "fdl/model/ErrorText.hpp"
#include "fdl/engine/SlowWatch.hpp"

using Catch::Approx;

#include <filesystem>
#include <fstream>

#include <nlohmann/json.hpp>  // IWYU pragma: keep

#include "fdl/util/Checksum.hpp"
#include "fdl/net/Hls.hpp"
#include "fdl/util/Leftovers.hpp"
#include "fdl/media/Media.hpp"
#include "fdl/media/MediaLookup.hpp"
#include "fdl/model/Schedule.hpp"
#include "fdl/model/Segment.hpp"
#include "fdl/model/Settings.hpp"
#include "fdl/storage/Store.hpp"
#include "fdl/net/Url.hpp"
#include "fdl/update/Release.hpp"
#include <openssl/evp.h>

#include <sqlite3.h>

using namespace fdl;
namespace fs = std::filesystem;

TEST_CASE("Url::parse") {
    auto u = Url::parse("HTTPS://user:pw@Example.COM:8443/a/b%20c.zip?x=1#frag");
    REQUIRE(u);
    CHECK(u->scheme == "https");
    CHECK(u->host == "example.com");
    CHECK(u->port == 8443);
    CHECK(u->path == "/a/b%20c.zip");
    CHECK(u->query == "x=1");

    auto v6 = Url::parse("http://[::1]:8080");
    REQUIRE(v6);
    CHECK(v6->host == "[::1]");
    CHECK(v6->port == 8080);
    CHECK(v6->path == "/");

    CHECK_FALSE(Url::parse("not a url"));
    CHECK_FALSE(Url::parse("http://"));
    CHECK_FALSE(Url::parse("http://host:99999999/"));
}

TEST_CASE("file names") {
    CHECK(percentDecode("a%20b%2Fc%zz") == "a b/c%zz");
    CHECK(fileNameFromUrl("https://x.org/dir/My%20File.tar.gz?token=1") == "My File.tar.gz");
    CHECK(fileNameFromUrl("https://x.org/") == "");
    CHECK(sanitizeFileName("a/b\\c:d*e?.txt") == "a_b_c_d_e_.txt");
    CHECK(sanitizeFileName("..") == "");
    CHECK(sanitizeFileName("name. ") == "name");

    CHECK(fileNameFromContentDisposition(R"(attachment; filename="report; final.pdf")") == "report; final.pdf");
    CHECK(fileNameFromContentDisposition("attachment; filename=plain.bin") == "plain.bin");
    CHECK(fileNameFromContentDisposition(
              R"(attachment; filename="fallback.txt"; filename*=UTF-8''%E2%82%AC%20rates.txt)") ==
          "\xE2\x82\xAC rates.txt");
    CHECK(fileNameFromContentDisposition(R"(attachment; filename="../../etc/passwd")") == "passwd");
    CHECK(fileNameFromContentDisposition("inline") == "");
}

TEST_CASE("uniquePath") {
    auto dir = fs::temp_directory_path() / "fdl-test-unique";
    fs::remove_all(dir);
    fs::create_directories(dir);
    CHECK(uniquePath(dir / "a.txt") == dir / "a.txt");
    std::ofstream(dir / "a.txt") << "x";
    CHECK(uniquePath(dir / "a.txt") == dir / "a (1).txt");
    std::ofstream(dir / "a (1).txt") << "x";
    CHECK(uniquePath(dir / "a.txt") == dir / "a (2).txt");
    fs::remove_all(dir);
}

static void checkCovers(const std::vector<Segment>& segs, std::int64_t size) {
    auto sorted = segs;
    std::sort(sorted.begin(), sorted.end(), [](auto& a, auto& b) { return a.start < b.start; });
    std::int64_t pos = 0;
    for (auto& s : sorted) {
        CHECK(s.start == pos);
        pos = s.end + 1;
    }
    CHECK(pos == size);
}

TEST_CASE("splitInitial") {
    auto segs = splitInitial(1000, 3, 1);
    REQUIRE(segs.size() == 3);
    checkCovers(segs, 1000);
    CHECK(segs[0].length() == 334);

    CHECK(splitInitial(100, 8, 64).size() == 1);   // too small to split
    CHECK(splitInitial(1 << 20, 32, 1 << 18).size() == 4);
    CHECK(splitInitial(-1, 8, 1).front().end == -1);
}

TEST_CASE("SegmentTable is 16 bytes a segment and splits like before") {
    CHECK(sizeof(SegmentTable::Span) == 16);
    SegmentTable t;
    REQUIRE(t.assign(splitInitial(1000, 2, 1), 1000));  // [0,499] [500,999]
    t.advance(0, 400);                                   // 100 left
    t.advance(1, 100);                                   // 400 left
    CHECK(t.downloaded() == 500);
    CHECK(t.start(1) == 500);
    auto tail = t.splitLargest(10, [](std::size_t) { return true; });
    REQUIRE(tail);
    CHECK(*tail == 2);
    CHECK(t.end(1) == 799);
    CHECK(t.start(2) == 800);
    CHECK(t.end(2) == 999);
    CHECK(t.downloaded() == 500);  // a split moves no bytes
    std::int64_t remaining = 0;
    for (std::size_t i = 0; i < t.size(); ++i) remaining += t.remaining(i);
    CHECK(remaining == 100 + 200 + 200);

    // Only the segments the caller offers are candidates; too little left is not split.
    CHECK_FALSE(t.splitLargest(60, [](std::size_t i) { return i == 0; }));  // 100 left < 2 * 60
    SegmentTable small;
    REQUIRE(small.assign({{0, 15, 0}}, 16));
    CHECK_FALSE(small.splitLargest(10, [](std::size_t) { return true; }));
    SegmentTable done;
    REQUIRE(done.assign({{0, 99, 100}}, 100));
    CHECK(done.complete(0));
    CHECK(done.allComplete());
}

TEST_CASE("SegmentTable merges finished neighbours and reads any order") {
    SegmentTable t;
    // Unsorted input (as an older resume file may be) is put in order.
    REQUIRE(t.assign({{500, 999, 500}, {0, 249, 250}, {250, 499, 10}}, 1000));
    CHECK(t.size() == 3);
    CHECK(t.start(2) == 500);
    CHECK(t.downloaded() == 760);
    CHECK_FALSE(t.mergeNext(0));  // segment 1 is not finished
    t.advance(1, 240);
    CHECK(t.mergeNext(0));
    CHECK(t.size() == 2);
    CHECK(t.start(1) == 500);
    CHECK(t.end(0) == 499);
    CHECK(t.mergeNext(0));
    CHECK(t.size() == 1);
    CHECK(t.allComplete());
    CHECK(t.downloaded() == 1000);
    std::vector<Segment> out;
    t.snapshot(out);
    REQUIRE(out.size() == 1);
    CHECK(out[0].start == 0);
    CHECK(out[0].end == 999);
    CHECK(out[0].downloaded == 1000);
}

TEST_CASE("SegmentTable refuses pieces that do not tile the file") {
    SegmentTable t;
    CHECK_FALSE(t.assign({{0, 99, 0}, {101, 199, 0}}, 200));   // a hole
    CHECK_FALSE(t.assign({{0, 120, 0}, {100, 199, 0}}, 200));  // an overlap
    CHECK_FALSE(t.assign({{0, 99, 0}}, 200));                  // too short
    CHECK_FALSE(t.assign({{0, 99, 120}, {100, 199, 0}}, 200)); // more bytes than the piece has
    CHECK_FALSE(t.assign({}, 200));
    CHECK(t.size() == 0);
    t.assignWhole(-1);
    CHECK(t.end(0) == -1);
    t.advance(0, 7);
    t.closeAtPos(0);
    CHECK(t.complete(0));
    CHECK(t.downloaded() == 7);
    t.assignWhole(50);
    t.advance(0, 20);
    t.rewind(0);
    CHECK(t.downloaded() == 0);
    CHECK(t.pos(0) == 0);
}

TEST_CASE("Schedule") {
    Schedule s;
    std::tm t{};
    t.tm_hour = 12;
    CHECK(s.allows(t));  // disabled
    s.enabled = true;
    s.startMinute = 22 * 60;
    s.stopMinute = 6 * 60;
    CHECK_FALSE(s.allows(t));
    t.tm_hour = 23;
    CHECK(s.allows(t));
    t.tm_hour = 3;
    CHECK(s.allows(t));
    s.startMinute = 9 * 60;
    s.stopMinute = 17 * 60;
    CHECK(!s.allows(t));
    t.tm_hour = 9;
    CHECK(s.allows(t));
}

TEST_CASE("The accent colour survives a round trip and unknown names fall back to blue") {
    auto s = Settings::defaults();
    CHECK(s.accent == "blue");
    s.accent = "rose";
    CHECK(nlohmann::json(s).get<Settings>().accent == "rose");
    auto j = nlohmann::json(s);
    j["accent"] = "chartreuse";
    CHECK(j.get<Settings>().accent == "blue");
}

TEST_CASE("Settings categories and JSON round trip") {
    auto s = Settings::defaults();
    s.downloadDir = "/dl";
    REQUIRE(s.categoryFor("movie.MKV"));
    CHECK(s.categoryFor("movie.MKV")->name == "Video");
    CHECK(s.categoryFor("noext") == nullptr);
    CHECK(s.dirFor("a.zip") == fs::path("/dl/Compressed"));
    CHECK(s.dirFor("a.unknown") == fs::path("/dl"));
    s.useCategories = false;
    CHECK(s.dirFor("a.zip") == fs::path("/dl"));

    s.connections = 16;
    s.speedLimit = 12345;
    s.schedule.enabled = true;
    nlohmann::json j = s;
    auto back = j.get<Settings>();
    CHECK(back.connections == 16);
    CHECK(back.speedLimit == 12345);
    CHECK(back.schedule.enabled);
    CHECK_FALSE(back.useCategories);
    CHECK(back.categories.size() == s.categories.size());

    auto clamped = nlohmann::json{{"connections", 500}}.get<Settings>();
    CHECK(clamped.connections == 32);
}

TEST_CASE("Store") {
    auto file = fs::temp_directory_path() / "fdl-test-store.db";
    fs::remove(file);
    {
        Store st(file);
        CHECK(st.nextId() == 1);
        DownloadRecord r;
        r.id = st.nextId();
        r.request.url = "http://x/a.zip";
        r.request.cookies = "k=v";
        r.request.headers = {"X-A: 1"};
        r.path = "/tmp/a.zip";
        r.size = 100;
        r.state = State::Paused;
        r.category = "Compressed";
        st.upsert(r);
        r.downloaded = 50;
        st.upsert(r);
        CHECK(st.nextId() == 2);

        auto got = st.get(1);
        REQUIRE(got);
        CHECK(got->downloaded == 50);
        CHECK(got->state == State::Paused);
        CHECK(got->request.cookies == "k=v");
        CHECK(got->request.headers == std::vector<std::string>{"X-A: 1"});
        CHECK(got->addedAt > 0);

        st.setSetting("k", "v1");
        st.setSetting("k", "v2");
        CHECK(st.setting("k") == "v2");
        CHECK_FALSE(st.setting("missing"));
    }
    {
        Store st(file);
        CHECK(st.all().size() == 1);
        st.remove(1);
        CHECK(st.all().empty());
    }
    fs::remove(file);
    fs::remove(fs::path(file.string() + "-wal"));
    fs::remove(fs::path(file.string() + "-shm"));
}

// ---- speed meter / connection controller ------------------------------------------

#include <archive.h>
#include <archive_entry.h>

#include <random>

#include "fdl/engine/ConnectionController.hpp"
#include "fdl/util/Extract.hpp"
#include "fdl/engine/RetryPolicy.hpp"
#include "fdl/util/RateEstimator.hpp"
#include "fdl/util/SpeedMeter.hpp"

TEST_CASE("SpeedMeter averages over its window and resets on a drop") {
    using namespace std::chrono_literals;
    SpeedMeter m(5s);
    auto t0 = SpeedMeter::Clock::time_point{};
    CHECK(m.bytesPerSecond() == 0);
    // Bursty: 0 B in odd seconds, 2000 B in even seconds -> steady 1000 B/s.
    std::int64_t total = 0;
    for (int s = 0; s <= 10; ++s) {
        if (s % 2 == 0) total += 2000;
        m.sample(total, t0 + std::chrono::seconds(s));
    }
    CHECK(m.bytesPerSecond() == Approx(1000).margin(250));
    m.sample(10, t0 + 11s);  // new stream started
    CHECK(m.bytesPerSecond() == 0);
}

TEST_CASE("SpeedMeter stays accurate when sampled far more often than it keeps points") {
    using namespace std::chrono_literals;
    SpeedMeter m(5s);
    auto t0 = SpeedMeter::Clock::time_point{};
    std::int64_t total = 0;
    for (int ms = 0; ms <= 20000; ms += 10) {  // 100 Hz, a steady 4000 B/s
        total += 40;
        m.sample(total, t0 + std::chrono::milliseconds(ms));
    }
    CHECK(m.bytesPerSecond() == Approx(4000).margin(200));
}

TEST_CASE("A stalled connection counts as push-back, a missing file does not") {
    CHECK(classifyFailure(0, CURLE_OPERATION_TIMEDOUT) == Failure::Pushback);
    CHECK(classifyFailure(503, CURLE_HTTP_RETURNED_ERROR) == Failure::Pushback);
    CHECK(classifyFailure(404, CURLE_HTTP_RETURNED_ERROR) == Failure::Fatal);
    CHECK(classifyFailure(500, CURLE_HTTP_RETURNED_ERROR) == Failure::Transient);
}

TEST_CASE("RateEstimator keeps the shown rate steady and the ETA counting down") {
    using namespace std::chrono_literals;
    RateEstimator r;
    auto t0 = RateEstimator::Clock::time_point{} + 100s;
    std::int64_t total = 0;
    // A steady 10 MB/s with bursty reports (alternately 6 and 14 MB/s): the shown rate stays near 10.
    double lo = 1e18, hi = 0;
    for (int k = 0; k <= 80; ++k) {
        total += (k % 2 ? 6'000'000 : 14'000'000) / 4;  // every 250 ms
        r.sample(total, t0 + k * 250ms);
        if (k > 40) {
            lo = std::min(lo, r.bytesPerSecond());
            hi = std::max(hi, r.bytesPerSecond());
        }
    }
    CHECK(r.bytesPerSecond() == Approx(10e6).margin(0.6e6));
    CHECK(hi - lo < 1.0e6);  // the shown number moves by less than 1 MB/s while the input swings by 8

    // ETA: counts down second by second without jumping.
    auto now = t0 + 20s;
    double e0 = r.eta(500'000'000, now);
    CHECK(e0 == Approx(50).margin(4));
    double e1 = r.eta(490'000'000, now + 1s);  // one second later, 10 MB less: 49 s
    CHECK(e1 == Approx(e0 - 1).margin(0.5));
    // A small wobble in the estimate does not move it: remaining says 47 s, shown stays ~48.
    double e2 = r.eta(470'000'000, now + 2s);
    CHECK(e2 == Approx(e1 - 1).margin(0.6));

    // A real change (the download slows to a quarter) is followed, but gradually.
    for (int k = 81; k <= 200; ++k) {
        total += 625'000;  // 2.5 MB/s
        r.sample(total, t0 + k * 250ms);
    }
    CHECK(r.bytesPerSecond() == Approx(2.5e6).margin(0.4e6));

    // A restart (the counter goes down) forgets everything.
    r.sample(0, t0 + 300s);
    CHECK(r.bytesPerSecond() == 0);
    CHECK(r.eta(1000, t0 + 300s) < 0);
}

TEST_CASE("ConnectionController: slow start, plateau, push-back") {
    ConnectionController c(16, 2);
    CHECK(c.target() == 2);
    // Speed doubles with connections: slow start doubles the window.
    c.update(100, 0, 2, 2);
    CHECK(c.target() == 4);
    c.update(200, 0, 4, 4);
    CHECK(c.target() == 8);
    // 8 connections give no more than 4 did. One flat interval may be noise: keep going.
    c.update(205, 0, 8, 6);
    CHECK(c.inSlowStart());
    CHECK(c.target() == 8);
    // A second one in a row: halve and leave slow start.
    c.update(206, 0, 8, 8);
    CHECK_FALSE(c.inSlowStart());
    CHECK(c.target() == 4);
    CHECK(c.wmax() == Approx(8));
    // Growth only while all allowed connections are busy.
    int before = c.target();
    for (double t = 10; t < 30; t += 2) c.update(200 + t * 20, 0, 1, t);
    CHECK(c.target() == before);
    // Busy and improving: CUBIC regrowth towards and past Wmax, capped at max.
    for (double t = 30, sp = 1000; t < 80; t += 2, sp *= 1.2) c.update(sp, 0, c.target(), t);
    CHECK(c.target() == 16);
    // Server says 429: multiplicative decrease by 0.7.
    c.update(1e6, 1, 16, 82);
    CHECK(c.target() == 11);
    CHECK(c.wmax() == Approx(16));
}

TEST_CASE("ConnectionController without plateau back-off: flat throughput keeps the maximum") {
    ConnectionController c(8, 8, false);
    for (double t = 2; t < 40; t += 2) c.update(1000, 0, c.target(), t);
    CHECK(c.target() == 8);
    c.update(1000, 1, 8, 42);  // push-back still shrinks it ...
    CHECK(c.target() < 8);
    for (double t = 44; t < 70; t += 2) c.update(1000, 0, c.target(), t);
    CHECK(c.target() == 8);  // ... and it regrows
}

TEST_CASE("playlists: which addresses are lists, and how their entries are read") {
    CHECK(isPlaylistUrl("https://www.youtube.com/playlist?list=PL123"));
    CHECK_FALSE(isPlaylistUrl("https://www.youtube.com/watch?v=abc&list=PL123"));  // the video that was clicked
    CHECK_FALSE(isPlaylistUrl("https://example.com/playlist?list=1"));
    std::string error;
    auto list = parsePlaylistJson(R"({"_type":"playlist","title":"T","entries":[
        {"id":"a","title":"One","duration":61,"thumbnails":[{"url":"http://t/1.jpg"}]},
        {"id":"b","title":"[Private video]"}]})", &error);
    REQUIRE(list);
    CHECK(list->title == "T");
    REQUIRE(list->entries.size() == 2);
    CHECK(list->entries[0].url == "https://www.youtube.com/watch?v=a");
    CHECK(list->entries[0].thumbnail == "http://t/1.jpg");
    CHECK(list->entries[0].available);
    CHECK_FALSE(list->entries[1].available);
    CHECK_FALSE(parsePlaylistJson(R"({"id":"x","title":"a video"})", &error));
}

TEST_CASE("ConnectionController probes above the setting only while throughput follows") {
    ConnectionController c(8, 8, false, 16);  // many small requests: latency-bound at first
    REQUIRE(c.target() == 8);
    double speed = 100;
    for (int i = 0; i < 3; ++i) {  // each step up pays off
        c.update(speed, 0, c.target(), 2.0 * i);
        speed *= 1.2;
    }
    CHECK(c.target() > 8);
    int high = c.target();  // NOLINT
    int above = 0;  // the link is full: probes are tried, found useless, and spaced further apart
    for (int i = 0; i < 40; ++i) {
        c.update(speed, 0, c.target(), 10.0 + 2 * i);
        above += c.target() > high;
    }
    CHECK(above < 12);
    c.update(speed, 1, c.target(), 40.0);  // push-back ends probing for good
    for (int i = 0; i < 40; ++i) c.update(speed, 0, c.target(), 42.0 + 2 * i);
    CHECK(c.target() <= 8);
}

TEST_CASE("ConnectionController with initial == max is fixed") {
    ConnectionController c(8, 8);
    for (double t = 2; t < 20; t += 2) c.update(100, 0, 8, t);
    CHECK(c.target() >= 4);  // a plateau may shed some, never below beta*max
    ConnectionController one(1, 1);
    one.update(0, 3, 1, 2);
    CHECK(one.target() == 1);
}

// ---- extraction -------------------------------------------------------------------

namespace {
struct Entry {
    std::string name;
    std::string data;
};

void writeArchive(const fs::path& file, const std::vector<Entry>& entries, bool zip) {
    archive* a = archive_write_new();
    if (zip) {
        archive_write_set_format_zip(a);
    } else {
        archive_write_set_format_pax_restricted(a);
        archive_write_add_filter_gzip(a);
    }
    REQUIRE(archive_write_open_filename(a, file.string().c_str()) == ARCHIVE_OK);
    for (const auto& e : entries) {
        archive_entry* en = archive_entry_new();
        archive_entry_set_pathname(en, e.name.c_str());
        archive_entry_set_size(en, static_cast<la_int64_t>(e.data.size()));
        archive_entry_set_filetype(en, AE_IFREG);
        archive_entry_set_perm(en, 0644);
        archive_write_header(a, en);
        archive_write_data(a, e.data.data(), e.data.size());
        archive_entry_free(en);
    }
    archive_write_close(a);
    archive_write_free(a);
}

std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
}  // namespace

TEST_CASE("isArchive / extractDestination") {
    CHECK(isArchive("a.zip"));
    CHECK(isArchive("a.TAR.GZ"));
    CHECK(isArchive("x.tar.zst"));
    CHECK_FALSE(isArchive("movie.mp4"));
    CHECK_FALSE(isArchive("debian.iso"));
    auto dir = fs::temp_directory_path() / "fdl-test-dest";
    fs::remove_all(dir);
    fs::create_directories(dir / "pkg");
    CHECK(extractDestination(dir / "pkg.tar.gz") == dir / "pkg (1)");
    CHECK(extractDestination(dir / "other.zip") == dir / "other");
    fs::remove_all(dir);
}

TEST_CASE("extractArchive: parallel zip, sequential tar.gz, zip-slip") {
    auto dir = fs::temp_directory_path() / "fdl-test-extract";
    fs::remove_all(dir);
    fs::create_directories(dir);
    std::mt19937 rng(42);
    std::vector<Entry> entries;
    for (int i = 0; i < 24; ++i) {
        std::string data(10000 + i * 3000, '\0');
        for (auto& ch : data) ch = static_cast<char>('a' + rng() % 4);  // compressible
        entries.push_back({"sub" + std::to_string(i % 3) + "/file" + std::to_string(i) + ".txt", data});
    }

    for (bool zip : {true, false}) {
        auto file = dir / (zip ? "a.zip" : "a.tar.gz");
        auto out = dir / (zip ? "zip-out" : "tgz-out");
        writeArchive(file, entries, zip);
        ExtractProgress p;
        auto r = extractArchive(file, out, 4, p);
        INFO(r.error);
        REQUIRE(r.ok);
        CHECK(r.files == int(entries.size()));
        CHECK(p.threads == (zip ? 4 : 1));
        CHECK(p.done == p.total);
        for (const auto& e : entries) CHECK(slurp(out / e.name) == e.data);
    }

    auto evil = dir / "evil.zip";
    writeArchive(evil, {{"../escaped.txt", "x"}, {"/tmp/fdl-abs-escape.txt", "y"}, {"ok.txt", "fine"}}, true);
    ExtractProgress p;
    auto r = extractArchive(evil, dir / "evil-out", 2, p);
    CHECK(r.ok);
    CHECK(slurp(dir / "evil-out" / "ok.txt") == "fine");
    CHECK_FALSE(fs::exists(dir / "escaped.txt"));
    CHECK_FALSE(fs::exists("/tmp/fdl-abs-escape.txt"));
    fs::remove_all(dir);
}

// ---- media format selection --------------------------------------------------------

#include "fdl/media/Media.hpp"

namespace {
const char* kYtJson = R"({
  "id": "abc123", "title": "My: Video/Title", "extractor_key": "Youtube", "duration": 100,
  "formats": [
    {"format_id": "sb0", "ext": "mhtml", "vcodec": "none", "acodec": "none", "url": "https://x/sb", "protocol": "mhtml"},
    {"format_id": "140", "ext": "m4a", "vcodec": "none", "acodec": "mp4a.40.2", "abr": 129, "filesize": 1600000,
     "url": "https://g/140", "protocol": "https", "downloader_options": {"http_chunk_size": 10485760},
     "http_headers": {"User-Agent": "UA", "Accept": "*/*"}},
    {"format_id": "141", "ext": "m4a", "vcodec": "none", "acodec": "mp4a.40.2", "abr": 50, "url": "https://g/141", "protocol": "https",
     "cookies": "sid=abc; Domain=.example.com; Path=/; Secure; Expires=1792445410; pref=x; HttpOnly"},
    {"format_id": "140-drc", "ext": "m4a", "vcodec": "none", "acodec": "mp4a.40.2", "abr": 130, "url": "https://g/140d", "protocol": "https"},
    {"format_id": "251", "ext": "webm", "vcodec": "none", "acodec": "opus", "abr": 140, "filesize": 1700000, "url": "https://g/251", "protocol": "https"},
    {"format_id": "18", "ext": "mp4", "vcodec": "avc1.42001E", "acodec": "mp4a.40.2", "height": 360, "fps": 30, "tbr": 500, "url": "https://g/18", "protocol": "https"},
    {"format_id": "136", "ext": "mp4", "vcodec": "avc1.4d401f", "acodec": "none", "height": 720, "fps": 30, "tbr": 1500, "filesize": 18000000, "url": "https://g/136", "protocol": "https"},
    {"format_id": "247", "ext": "webm", "vcodec": "vp9", "acodec": "none", "height": 720, "fps": 30, "tbr": 1200, "url": "https://g/247", "protocol": "https"},
    {"format_id": "299", "ext": "mp4", "vcodec": "avc1.64002a", "acodec": "none", "height": 1080, "fps": 60, "tbr": 4000, "url": "https://g/299", "protocol": "https"},
    {"format_id": "399", "ext": "mp4", "vcodec": "av01.0.08M.08", "acodec": "none", "height": 1080, "fps": 60, "tbr": 2500, "url": "https://g/399", "protocol": "https"},
    {"format_id": "hls-2160", "ext": "mp4", "vcodec": "vp09", "acodec": "none", "height": 2160, "fps": 30, "tbr": 15000, "url": "https://g/m3u8", "protocol": "m3u8_native"}
  ]})";
}

TEST_CASE("parseYtdlpJson + mediaOptions") {
    std::string err;
    auto info = parseYtdlpJson(kYtJson, &err);
    REQUIRE(info);
    CHECK(info->title == "My: Video/Title");
    CHECK(info->formats.size() == 10);  // storyboard dropped
    auto c = std::find_if(info->formats.begin(), info->formats.end(), [](auto& f) { return f.id == "141"; });
    CHECK(c->cookies == "sid=abc; pref=x");
    auto opts = mediaOptions(*info);
    std::vector<std::string> ids;
    for (auto& o : opts) ids.push_back(o.id);
    CHECK(ids == std::vector<std::string>{"v2160-mp4", "v1080-mp4", "v720-mp4", "v720-webm", "v360-mp4", "a-mp3", "a-m4a"});
    CHECK(opts[1].label == "1080p60 MP4");
    CHECK(opts[2].size == 18000000 + 1600000);  // 720p mp4 + m4a audio
    CHECK_FALSE(parseYtdlpJson("{\"_type\":\"playlist\"}", &err));
    CHECK_FALSE(parseYtdlpJson("not json", &err));
}

TEST_CASE("selectMedia") {
    auto info = *parseYtdlpJson(kYtJson);
    auto s = selectMedia(info, "v1080-mp4");
    REQUIRE(s);
    CHECK(s->video->id == "299");  // avc1 preferred over av01 for MP4
    CHECK(s->audio->id == "140");  // non-DRC m4a
    CHECK(s->ext == "mp4");
    CHECK(s->post == PostProcess::Merge);
    CHECK(s->audio->chunkSize == 10485760);
    CHECK(s->audio->headers.size() == 2);

    s = selectMedia(info, "v720-webm");
    REQUIRE(s);
    CHECK(s->video->id == "247");
    CHECK(s->audio->id == "251");
    CHECK(s->ext == "webm");

    s = selectMedia(info, "v360-mp4");  // progressive: one file, no merge
    REQUIRE(s);
    CHECK(s->video->id == "18");
    CHECK_FALSE(s->audio);
    CHECK(s->post == PostProcess::None);

    s = selectMedia(info, "v2160-mp4");  // only HLS: fdl fetches the fragments itself
    REQUIRE(s);
    CHECK(s->video->id == "hls-2160");
    CHECK(s->audio->id == "140");
    CHECK(s->post == PostProcess::Merge);
    s = selectMedia(info, "v900-mp4");  // not offered: closest below
    REQUIRE(s);
    CHECK(s->video->id == "136");

    s = selectMedia(info, "a-mp3");
    REQUIRE(s);
    CHECK(s->post == PostProcess::ToMp3);
    CHECK(s->ext == "mp3");
    s = selectMedia(info, "a-m4a");
    REQUIRE(s);
    CHECK(s->audio->id == "140");
    CHECK(s->post == PostProcess::Remux);

    CHECK(mediaFileName(info, "mp4") == "My_ Video_Title [abc123].mp4");
    MediaInfo generic;
    generic.title = "Show";
    generic.id = "794359?token=secret&expires=1";
    CHECK(mediaFileName(generic, "mp4") == "Show [794359].mp4");
    generic.title = "794359";
    CHECK(mediaFileName(generic, "mp4") == "794359.mp4");
    CHECK(ytdlpArgsFor("v1080-mp4")[1] == "bv*[height<=1080]+ba/b[height<=1080]");
}

// ---- HLS -----------------------------------------------------------------------------------

TEST_CASE("resolveUrl") {
    CHECK(resolveUrl("https://h/a/b/pl.m3u8?t=1", "seg1.ts") == "https://h/a/b/seg1.ts");
    CHECK(resolveUrl("https://h/a/b/pl.m3u8", "../k/key.bin?x=2") == "https://h/a/k/key.bin?x=2");
    CHECK(resolveUrl("https://h/a/pl.m3u8", "/root.ts") == "https://h/root.ts");
    CHECK(resolveUrl("https://h/a/pl.m3u8", "https://cdn/x.ts") == "https://cdn/x.ts");
}

TEST_CASE("parseHlsPlaylist: media playlist") {
    const char* text =
        "#EXTM3U\r\n"
        "#EXT-X-VERSION:7\n"
        "#EXT-X-MEDIA-SEQUENCE:5\n"
        "#EXT-X-MAP:URI=\"init.mp4\",BYTERANGE=\"700@0\"\n"
        "#EXTINF:4.0,\n"
        "#EXT-X-BYTERANGE:1000@700\n"
        "main.mp4\n"
        "#EXTINF:4.0,title, with comma\n"
        "#EXT-X-BYTERANGE:500\n"
        "main.mp4\n"
        "#EXT-X-KEY:METHOD=AES-128,URI=\"https://k/key?id=1\",IV=0x0102\n"
        "#EXTINF:2.5,\n"
        "seg/3.ts?tok=a\n"
        "#EXT-X-KEY:METHOD=AES-128,URI=\"https://k/key?id=1\"\n"
        "#EXTINF:2,\n"
        "seg/4.ts\n"
        "#EXT-X-KEY:METHOD=NONE\n"
        "#EXTINF:1,\n"
        "seg/5.ts\n"
        "#EXT-X-ENDLIST\n";
    std::string err;
    auto pl = parseHlsPlaylist(text, "https://h/v/index.m3u8", &err);
    REQUIRE(pl);
    CHECK_FALSE(pl->master);
    CHECK(pl->endList);
    REQUIRE(pl->entries.size() == 6);
    CHECK(pl->duration() == Approx(13.5));
    const auto& e = pl->entries;
    CHECK(e[0].url == "https://h/v/init.mp4");
    CHECK(e[0].duration == 0);
    CHECK((e[0].offset == 0 && e[0].length == 700));
    CHECK((e[1].offset == 700 && e[1].length == 1000));
    CHECK((e[2].offset == 1700 && e[2].length == 500));  // continues the previous range
    CHECK(e[3].url == "https://h/v/seg/3.ts?tok=a");
    REQUIRE(pl->keyUrls.size() == 1);  // same key URI: one fetch
    CHECK(e[3].key == 0);
    CHECK((e[3].iv[14] == 1 && e[3].iv[15] == 2 && e[3].iv[0] == 0));  // explicit IV
    CHECK(e[4].key == 0);
    CHECK((e[4].iv[15] == 8 && e[4].iv[14] == 0));  // implicit: media sequence 5 + 3 segments before
    CHECK(e[5].key == -1);
    CHECK(e[1].key == -1);
}

TEST_CASE("parseHlsPlaylist: master, live, DRM, garbage") {
    const char* master =
        "#EXTM3U\n"
        "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aud\",NAME=\"English\",URI=\"a/eng.m3u8\"\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=800000,CODECS=\"avc1.4d401f,mp4a.40.2\",AUDIO=\"aud\"\n"
        "lo/index.m3u8\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=3000000,AUDIO=\"aud\"\n"
        "hi/index.m3u8\n";
    auto pl = parseHlsPlaylist(master, "https://h/master.m3u8");
    REQUIRE(pl);
    CHECK(pl->master);
    REQUIRE(pl->variants.size() == 2);
    CHECK(pl->variants[1].url == "https://h/hi/index.m3u8");
    CHECK(pl->variants[1].bandwidth == 3000000);
    CHECK(pl->variants[0].audioGroup == "aud");
    CHECK(pl->audioGroupsWithUri == std::vector<std::string>{"aud"});

    auto live = parseHlsPlaylist("#EXTM3U\n#EXTINF:2,\na.ts\n", "https://h/x.m3u8");
    REQUIRE(live);
    CHECK_FALSE(live->endList);

    std::string err;
    CHECK_FALSE(parseHlsPlaylist("#EXTM3U\n#EXT-X-KEY:METHOD=SAMPLE-AES,URI=\"skd://x\"\n#EXTINF:2,\na.ts\n", "https://h/", &err));
    CHECK(err.find("DRM") != std::string::npos);
    CHECK_FALSE(parseHlsPlaylist(
        "#EXTM3U\n#EXT-X-KEY:METHOD=AES-128,URI=\"k\",KEYFORMAT=\"com.apple.streamingkeydelivery\"\n#EXTINF:2,\na.ts\n",
        "https://h/", &err));
    CHECK_FALSE(parseHlsPlaylist("<html>nope</html>", "https://h/", &err));
    CHECK(err == "not an HLS playlist");
    CHECK_FALSE(parseHlsPlaylist("#EXTM3U\n#EXTINF:abc,\na.ts\n", "https://h/", &err));
    CHECK_FALSE(parseHlsPlaylist("#EXTM3U\n#EXT-X-ENDLIST\n", "https://h/", &err));  // empty
}

TEST_CASE("aes128Decrypt") {
    // openssl enc -aes-128-cbc -K 000102030405060708090a0b0c0d0e0f -iv 0f0e0d0c0b0a09080706050403020100 <<< "hello hls"
    const unsigned char cipher[] = {0x4e,  0x3e,  0x54,  0x15,  0x72,  0x0e,  0x43,  0x41,  0xfc,  0x57,  0x24,  0x1b,  0x62,  0xe0,  0x91,  0x5f};
    std::string key;
    std::array<std::uint8_t, 16> iv{};
    for (int i = 0; i < 16; ++i) {
        key.push_back(static_cast<char>(i));
        iv[i] = static_cast<std::uint8_t>(15 - i);
    }
    std::string data(reinterpret_cast<const char*>(cipher), sizeof cipher);
    std::string copy = data;
    REQUIRE(aes128Decrypt(data, key, iv));
    CHECK(data == "hello hls\n");
    key[0] = 'x';  // wrong key: bad padding (almost always)
    CHECK_FALSE(aes128Decrypt(copy, key, iv));
    CHECK_FALSE(aes128Decrypt(copy, "short", iv));
}

TEST_CASE("selectMedia with HLS formats (yt-dlp generic extractor)") {
    // Shapes as yt-dlp prints them for a master playlist with separate audio renditions.
    const char* json = R"({"id": "m", "title": "Show", "extractor_key": "Generic", "duration": 600, "formats": [
      {"format_id": "aud-ita", "ext": "mp4", "vcodec": "none", "url": "https://h/a/ita.m3u8", "protocol": "m3u8_native", "language": "it"},
      {"format_id": "aud-eng", "ext": "mp4", "vcodec": "none", "url": "https://h/a/eng.m3u8", "protocol": "m3u8_native", "language": "en"},
      {"format_id": "720", "ext": "mp4", "vcodec": "avc1.640020", "acodec": "none", "height": 720, "tbr": 2000, "url": "https://h/720.m3u8", "protocol": "m3u8_native"},
      {"format_id": "1080", "ext": "mp4", "vcodec": "avc1.640028", "acodec": "none", "height": 1080, "tbr": 4000, "url": "https://h/1080.m3u8", "protocol": "m3u8_native"},
      {"format_id": "dash-4k", "ext": "mp4", "vcodec": "avc1", "acodec": "none", "height": 2160, "tbr": 9000, "url": "https://h/x.mpd", "protocol": "http_dash_segments"}
    ]})";
    auto info = parseYtdlpJson(json);
    REQUIRE(info);
    CHECK(info->formats.size() == 5);  // audio renditions without acodec are kept
    auto s = selectMedia(*info, "v1080-mp4");
    REQUIRE(s);
    CHECK(s->video->id == "1080");
    CHECK(s->video->hls());
    REQUIRE(s->audio);
    CHECK(s->audio->hls());
    CHECK(s->post == PostProcess::Merge);
    CHECK(s->ext == "mp4");
    CHECK_FALSE(selectMedia(*info, "v2160-mp4"));  // DASH: still the yt-dlp fallback
    s = selectMedia(*info, "a-mp3");
    REQUIRE(s);
    CHECK(s->audio->hls());
    CHECK(s->post == PostProcess::ToMp3);

    // One muxed HLS stream: repacked from MPEG-TS into a real container.
    auto single = parseYtdlpJson(R"({"id": "s", "title": "S", "formats": [
      {"format_id": "0", "ext": "mp4", "vcodec": "avc1", "acodec": "mp4a.40.2", "height": 480, "url": "https://h/i.m3u8", "protocol": "m3u8_native"}]})");
    REQUIRE(single);
    s = selectMedia(*single, "best");
    REQUIRE(s);
    CHECK(s->post == PostProcess::Repack);
    CHECK(s->ext == "mp4");
}

TEST_CASE("audio tracks, language choice, subtitles") {
    // A typical streaming page: two audio languages and HLS subtitles (yt-dlp: ext "unknown_video"),
    // plus a YouTube-like subtitle offered in several file formats.
    const char* json = R"({"id": "e1", "title": "Ep", "formats": [
      {"format_id": "audio-Italian", "ext": "mp4", "vcodec": "none", "language": "ita", "format_note": "Italian", "url": "https://h/ita.m3u8", "protocol": "m3u8_native"},
      {"format_id": "audio-English", "ext": "mp4", "vcodec": "none", "language": "eng", "format_note": "English", "url": "https://h/eng.m3u8", "protocol": "m3u8_native"},
      {"format_id": "1080", "ext": "mp4", "vcodec": "avc1", "acodec": "none", "height": 1080, "url": "https://h/v.m3u8", "protocol": "m3u8_native"}],
      "subtitles": {
        "ita-forced": [{"ext": "unknown_video", "url": "https://h/s/itaf.m3u8"}],
        "en": [{"ext": "json3", "url": "https://y/j"}, {"ext": "vtt", "url": "https://y/v", "name": "English"}, {"ext": "srv3", "url": "https://y/s"}],
        "live_chat": [{"ext": "json", "url": "https://y/chat"}]}})";
    auto info = parseYtdlpJson(json);
    REQUIRE(info);
    auto tracks = audioTracks(*info);
    REQUIRE(tracks.size() == 2);
    CHECK(tracks[0].language == "ita");
    CHECK(tracks[1].note == "English");

    CHECK(selectMedia(*info, "best", "eng")->audio->id == "audio-English");
    CHECK(selectMedia(*info, "best", "ita")->audio->id == "audio-Italian");
    CHECK(selectMedia(*info, "best", "deu")->audio);  // not offered: still some audio
    CHECK(selectMedia(*info, "a-mp3", "eng")->audio->id == "audio-English");

    REQUIRE(info->subtitles.size() == 2);  // live chat isn't a subtitle
    auto sub = [&](const std::string& l) {
        return *std::find_if(info->subtitles.begin(), info->subtitles.end(), [&](auto& s) { return s.language == l; });
    };
    CHECK(sub("ita-forced").hls);
    CHECK(sub("ita-forced").ext == "vtt");
    CHECK_FALSE(sub("en").hls);
    CHECK(sub("en").url == "https://y/v");  // vtt preferred over json3/srv3
    CHECK(sub("en").name == "English");
}

TEST_CASE("joinWebVtt") {
    std::string segs =
        "WEBVTT\nX-TIMESTAMP-MAP=MPEGTS:900000,LOCAL:00:00:00.000\n\n00:01.000 --> 00:02.000\nOne\n\n"
        "\xEF\xBB\xBFWEBVTT\r\nX-TIMESTAMP-MAP=MPEGTS:900000,LOCAL:00:00:00.000\r\n\r\n00:03.000 --> 00:04.000\r\nTwo\r\n\r\n"
        "WEBVTT - comment\n\n00:05.000 --> 00:06.000\nThree WEBVTT\n";
    auto out = joinWebVtt(segs);
    CHECK(out.find("WEBVTT\nX-TIMESTAMP-MAP") == 0);
    CHECK(std::count(out.begin(), out.end(), 'W') == 2);  // one header + "Three WEBVTT"
    CHECK(out.find("One") != std::string::npos);
    CHECK(out.find("Two") != std::string::npos);
    CHECK(out.find("Three WEBVTT") != std::string::npos);
    CHECK(out.find("\xEF\xBB\xBF") == std::string::npos);
    std::string single = "WEBVTT\n\n00:01.000 --> 00:02.000\nHi\n";
    CHECK(joinWebVtt(single) == single);  // one segment: unchanged
}

TEST_CASE("webVttToSrt") {
    std::string vtt =
        "\xEF\xBB\xBFWEBVTT\r\nKind: captions\r\n\r\n"
        "NOTE a comment\r\n\r\n"
        "STYLE\r\n::cue { color: lime }\r\n\r\n"
        "intro\r\n01:05.315 --> 01:07.025 align:start position:10%\r\n<v Mario>Che cosa <i>hai</i> fatto?</v>\r\n\r\n"
        "1:01:09.278 --> 1:01:13.115\r\n<c.yellow>9 MESI</c> &amp; <00:00:10.000>PRIMA\r\nseconda riga\r\n\r\n"
        "bad --> 00:01.000\r\nignored\r\n";
    CHECK(webVttToSrt(vtt) ==
          "1\n00:01:05,315 --> 00:01:07,025\nChe cosa <i>hai</i> fatto?\n\n"
          "2\n01:01:09,278 --> 01:01:13,115\n9 MESI & PRIMA\nseconda riga\n\n");
    CHECK(webVttToSrt("WEBVTT\n").empty());
}

TEST_CASE("Store keeps the failure reason and migrates old databases") {
    auto db = fs::temp_directory_path() / "fdl-test-store-migrate.db";
    fs::remove(db);
    {  // the schema before the "error" column existed
        sqlite3* h = nullptr;
        REQUIRE(sqlite3_open(db.string().c_str(), &h) == SQLITE_OK);
        REQUIRE(sqlite3_exec(h,
                             "CREATE TABLE downloads(id INTEGER PRIMARY KEY, url TEXT NOT NULL, path TEXT NOT NULL DEFAULT '', "
                             "size INTEGER NOT NULL DEFAULT -1, downloaded INTEGER NOT NULL DEFAULT 0, status TEXT NOT NULL, "
                             "category TEXT NOT NULL DEFAULT '', added_at INTEGER NOT NULL, finished_at INTEGER NOT NULL DEFAULT 0, "
                             "request TEXT NOT NULL DEFAULT '{}');"
                             "INSERT INTO downloads(id, url, status, added_at) VALUES(1, 'https://x/a', 'failed', 0);",
                             nullptr, nullptr, nullptr) == SQLITE_OK);
        sqlite3_close(h);
    }
    {
        Store s(db);  // adds the column
        auto r = s.get(1);
        REQUIRE(r);
        CHECK(r->state == State::Failed);
        CHECK(r->error.empty());
        r->error = "fragment 51: HTTP 503";
        s.upsert(*r);
    }
    Store s(db);
    CHECK(s.get(1)->error == "fragment 51: HTTP 503");
}

TEST_CASE("parseChecksum") {
    auto s = parseChecksum(" SHA-256:" + std::string(64, 'A') + " ");
    REQUIRE(s);
    CHECK(s->algorithm == HashAlgorithm::Sha256);
    CHECK(s->hex == std::string(64, 'a'));
    CHECK(parseChecksum(std::string(32, 'f'))->algorithm == HashAlgorithm::Md5);
    CHECK(parseChecksum(std::string(40, '0'))->algorithm == HashAlgorithm::Sha1);
    CHECK(parseChecksum("sha512=" + std::string(128, '1'))->algorithm == HashAlgorithm::Sha512);
    CHECK(parseChecksum("MD5:" + std::string(32, 'f')));            // prefixes must match (case-insensitive)
    CHECK_FALSE(parseChecksum("abc"));                               // no supported digest has 3 hex digits
    CHECK(std::string(parseChecksum(std::string(128, 'b'))->hex.c_str()).size() == 128);  // terminated
    CHECK_FALSE(parseChecksum("md5:" + std::string(64, 'a')));  // length doesn't fit md5
    CHECK_FALSE(parseChecksum("xyz"));
    CHECK_FALSE(parseChecksum(""));

    auto f = fs::temp_directory_path() / "fdl-test-digest.txt";
    std::ofstream(f, std::ios::binary) << "abc";
    CHECK(fileDigest(f, "sha256") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(fileDigest(f, "md5") == "900150983cd24fb0d6963f7d28e17f72");
    CHECK_FALSE(fileDigest(f.string() + ".missing", "sha256"));
    fs::remove(f);
}

TEST_CASE("findLeftovers") {
    auto dir = fs::temp_directory_path() / "fdl-test-leftovers";
    fs::remove_all(dir);
    fs::create_directories(dir / "show.ts.fdlfrags");
    auto touch = [&](const std::string& name, int bytes = 1) { std::ofstream(dir / name) << std::string(bytes, 'x'); };
    touch("show.ts.fdlfrags/7", 100);
    for (auto n : {"show.ts.part", "show.ts.fdl.json", "old.bin.part", "ep.f4500.mp4.part-Frag51", "ep.f4500.mp4.ytdl",
                   "ep.fdltmp.mp4", "keep.mp4.part", "keep.f1.mp4", "movie.mp4", "notes.txt"})
        touch(n);
    auto found = findLeftovers({dir, dir / "."}, {"keep"});  // the same folder twice: listed once
    std::vector<std::string> names;
    for (const auto& l : found) names.push_back(l.path.filename().string());
    CHECK(names == std::vector<std::string>{"ep.f4500.mp4.part-Frag51", "ep.f4500.mp4.ytdl", "ep.fdltmp.mp4", "old.bin.part",
                                            "show.ts.fdl.json", "show.ts.fdlfrags", "show.ts.part"});
    auto frags = std::find_if(found.begin(), found.end(), [](auto& l) { return l.kind == "HLS fragments"; });
    REQUIRE(frags != found.end());
    CHECK(frags->size == 100);
    fs::remove_all(dir);
}

// ---- thread pool, processes, media lookups ----------------------------------------------

#include <condition_variable>
#include <thread>

#include "fdl/engine/WorkerPool.hpp"
#include "fdl/media/Cookies.hpp"
#include "fdl/media/MediaLookup.hpp"
#include "fdl/platform/Process.hpp"

TEST_CASE("WorkerPool: normal jobs before background ones, oldest background dropped") {
    std::mutex m;
    std::condition_variable cv;
    bool release = false;
    std::vector<std::string> order;
    WorkerPool pool("test-pool", 1, 2);
    std::atomic<bool> blocking{false};
    pool.submit([&](const std::stop_token&) {  // occupies the only thread while the others queue up
        blocking = true;
        std::unique_lock lk(m);
        cv.wait(lk, [&] { return release; });
    });
    while (!blocking) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    auto record = [&](std::string name) {
        return [&, name](const std::stop_token&) {
            std::lock_guard lk(m);
            order.push_back(name);
        };
    };
    pool.submit(record("bg1"), WorkerPool::Priority::Background);
    pool.submit(record("bg2"), WorkerPool::Priority::Background);
    pool.submit(record("bg3"), WorkerPool::Priority::Background);  // over the cap of 2: bg1 goes
    pool.submit(record("normal"));
    CHECK(pool.pending() == 3);
    {
        std::lock_guard lk(m);
        release = true;
    }
    cv.notify_all();
    for (int i = 0; i < 200 && pool.pending() > 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    pool.stop();
    CHECK(order == std::vector<std::string>{"normal", "bg2", "bg3"});
}

TEST_CASE("WorkerPool: stop() drops queued jobs and asks the running one to stop") {
    std::atomic<bool> started{false}, sawStop{false}, ranQueued{false};
    auto t0 = std::chrono::steady_clock::now();
    {
        WorkerPool pool("test-pool", 1);
        pool.submit([&](const std::stop_token& st) {
            started = true;
            while (!st.stop_requested()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            sawStop = true;
        });
        pool.submit([&](const std::stop_token&) { ranQueued = true; });
        while (!started) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }  // destructor: stop()
    CHECK(sawStop);
    CHECK_FALSE(ranQueued);
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(2));
}

#ifndef _WIN32  // needs POSIX sh / shell-script stand-ins
TEST_CASE("runProcess: output, exit code, timeout, cancellation") {
    auto sh = platform::findExecutable("sh");
    REQUIRE(!sh.empty());
    auto r = platform::runProcess(sh, {"-c", "echo out; echo err >&2; exit 3"}, std::chrono::seconds(10));
    CHECK(r.started);
    CHECK(r.exitCode == 3);
    CHECK(r.out == "out\n");
    CHECK(r.err == "err\n");

    auto t0 = std::chrono::steady_clock::now();
    r = platform::runProcess(sh, {"-c", "sleep 30"}, std::chrono::milliseconds(300));
    CHECK(r.timedOut);
    CHECK(r.exitCode == -1);
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(5));

    std::stop_source stop;
    std::jthread canceller([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        stop.request_stop();
    });
    t0 = std::chrono::steady_clock::now();
    r = platform::runProcess(sh, {"-c", "sleep 30"}, std::chrono::seconds(60), stop.get_token());
    CHECK(r.cancelled);
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(5));

    CHECK_FALSE(platform::runProcess("/nonexistent/program", {}, std::chrono::seconds(1)).started);
    CHECK(platform::findExecutable("surely-not-a-real-program-name").empty());
}

#endif
TEST_CASE("netscapeCookies") {
    auto text = netscapeCookies(R"([{"domain":"example.com","hostOnly":true,"path":"/","secure":true,"expirationDate":1800000000.5,"name":"sid","value":"a\tb"},
                                    {"domain":"example.org","hostOnly":false,"name":"x","value":"1"},
                                    {"name":"no-domain","value":"skip"}])");
    CHECK(text == "# Netscape HTTP Cookie File\n"
                  "example.com\tFALSE\t/\tTRUE\t1800000000\tsid\ta b\n"
                  ".example.org\tTRUE\t/\tFALSE\t0\tx\t1\n");
    CHECK(netscapeCookies("").empty());
    CHECK(netscapeCookies("not json").empty());
    CHECK(netscapeCookies("[]").empty());
}

#ifndef _WIN32  // needs POSIX sh / shell-script stand-ins
TEST_CASE("MediaLookups: prefetch, cache, fresh lookups, shared runs") {
    auto dir = fs::temp_directory_path() / "fdl-test-lookups";
    fs::remove_all(dir);
    fs::create_directories(dir);
    auto script = dir / "yt-dlp";
    {  // a fake yt-dlp: slow enough for requests to overlap, answers with one format
        std::ofstream f(script);
        f << "#!/bin/sh\nsleep 0.3\n"
             "echo '{\"id\":\"v1\",\"title\":\"T\",\"formats\":[{\"format_id\":\"18\",\"ext\":\"mp4\",\"vcodec\":\"avc1\","
             "\"acodec\":\"mp4a\",\"height\":360,\"url\":\"https://x/v.mp4\",\"protocol\":\"https\"}]}'\n";
    }
    fs::permissions(script, fs::perms::owner_all);
    WorkerPool pool("test-probe", 2);
    MediaLookups lookups(pool, script);

    std::mutex m;
    std::condition_variable cv;
    int answered = 0;
    std::vector<std::string> titles;
    auto done = [&](const MediaLookupResult& r) {
        std::lock_guard lk(m);
        titles.push_back(r.info ? r.info->title : "error: " + r.error);
        ++answered;
        cv.notify_all();
    };
    auto waitFor = [&](int n) {
        std::unique_lock lk(m);
        return cv.wait_for(lk, std::chrono::seconds(10), [&] { return answered >= n; });
    };

    lookups.prefetch("https://page/1", {});
    lookups.lookup("https://page/1", {}, false, done);  // joins the prefetch's run
    lookups.lookup("https://page/1", {}, false, done);
    REQUIRE(waitFor(2));
    CHECK(lookups.runs() == 1);
    lookups.lookup("https://page/1", {}, false, done);  // cached: answered at once, no run
    REQUIRE(waitFor(3));
    CHECK(lookups.runs() == 1);
    lookups.lookup("https://page/1", {}, true, done);  // fresh: runs again
    REQUIRE(waitFor(4));
    CHECK(lookups.runs() == 2);
    CHECK(titles == std::vector<std::string>(4, "T"));

    MediaLookups missing(pool, dir / "not-there");
    missing.lookup("https://page/2", {}, false, done);
    REQUIRE(waitFor(5));
    CHECK(titles.back().starts_with("error: cannot start yt-dlp"));
    pool.stop();
    fs::remove_all(dir);
}

#endif

#include "fdl/model/Habits.hpp"

TEST_CASE("Habits: ask first, then repeat what the user chose") {
    Habits h;
    auto keys = std::vector<std::string>{Habits::siteKey("https://www.example.com/watch?v=1")};
    CHECK(keys[0] == "site:example.com");
    CHECK(!h.judge(keys).known);

    Choice c;
    c.format = "v720-mp4";
    c.dir = "/media/videos";
    c.at = 1;
    h.record(keys[0], c);
    auto v = h.judge(keys);
    CHECK(v.known);
    CHECK(v.confident);
    CHECK(v.choice.dir == "/media/videos");

    c.format = "best";  // changed their mind: two different choices in a row
    c.at = 2;
    h.record(keys[0], c);
    CHECK(!h.judge(keys).confident);
    CHECK(h.judge(keys).choice.format == "best");  // still a preselection
    for (int k = 0; k < 3; ++k) h.record(keys[0], c);
    CHECK(h.judge(keys).confident);

    c.renamed = true;  // a typed name can't be repeated
    h.record(keys[0], c);
    CHECK(!h.judge(keys).confident);

    // Survives the round trip through JSON; the host-specific key wins over the fallback.
    auto again = Habits::fromJson(h.toJson());
    CHECK(again.judge(keys).known);
    CHECK(Habits::fileKey("https://dl.example.com/a/b/file.ZIP?x=1") == "file:dl.example.com|zip");
    Choice d;
    d.dir = "/other";
    again.record("file:dl.example.com|zip", d);
    CHECK(again.judge({"file:dl.example.com|zip", keys[0]}).choice.dir == "/other");
}

TEST_CASE("failures are explained, and say what a retry can do", "[errors]") {
    auto rename = fdl::explainError("cannot rename: No such file or directory");
    CHECK(rename.restart);
    CHECK_FALSE(rename.dead);
    CHECK(rename.text.find("folder") != std::string::npos);
    CHECK(fdl::explainError("ffmpeg: Invalid data found").restart);
    auto expired = fdl::explainError("the stream links expired (HTTP 403) and fresh ones could not be fetched (x)");
    CHECK(expired.dead);
    CHECK_FALSE(fdl::explainError("HTTP 503").restart);
    CHECK(fdl::explainError("").text.empty());
}

// ---- slow connection detection -------------------------------------------------------------

namespace {

// Four connections for 10 s in half-second steps. `burst`: each starts with a fast first
// megabyte, then 256 KiB/s; otherwise 256 KiB/s from the start. Returns true if a connection was flagged.
bool slowWatchFlags(bool burst) {
    using C = fdl::SlowWatch::Clock;
    fdl::SlowWatch w;
    const auto t0 = C::now();
    std::vector<fdl::Request> reqs(4);
    std::vector<fdl::Request*> active;
    for (auto& r : reqs) {
        r.startedAt = r.sampledAt = t0;
        active.push_back(&r);
    }
    std::int64_t bytes = 0;
    for (int step = 1; step <= 20; ++step) {
        bytes += burst && step == 1 ? 1 << 20 : 128 * 1024;
        const auto now = t0 + std::chrono::milliseconds(500 * step);
        for (auto* r : active) w.sample(*r, bytes, now);
        if (w.slowest(active, now, [](const fdl::Request&) { return std::int64_t{4} << 20; }, [](const fdl::Request&) { return true; }))
            return true;
    }
    return false;
}

}  // namespace

TEST_CASE("slow connection detection is quiet on a flat link and flags a decayed connection", "[slowwatch]") {
    CHECK_FALSE(slowWatchFlags(false));
    CHECK(slowWatchFlags(true));
}

// ---- updates ----------------------------------------------------------------------------------

TEST_CASE("versions order like semver") {
    using namespace fdl::update;
    auto v = [](const char* s) { return *parseVersion(s); };
    CHECK(v("v1.2.3") == v("1.2.3"));
    CHECK(isNewer(v("1.10.0"), v("1.9.9")));
    CHECK(isNewer(v("2.0.0"), v("1.99.99")));
    CHECK_FALSE(isNewer(v("1.2.3"), v("1.2.3")));
    CHECK(isNewer(v("1.0.0"), v("1.0.0-rc.1")));            // a release outranks its pre-releases
    CHECK_FALSE(isNewer(v("1.0.0-rc.1"), v("1.0.0")));
    CHECK(isNewer(v("1.0.0-rc.10"), v("1.0.0-rc.2")));      // numeric identifiers compare as numbers
    CHECK(isNewer(v("1.0.0-rc.1"), v("1.0.0-beta.9")));
    CHECK(isNewer(v("1.0.0-beta.1.1"), v("1.0.0-beta.1")));
    CHECK(v("1.2.3+build5") == v("1.2.3"));
    for (const char* bad : {"", "1.2", "1.2.x", "v", "1.2.3-", "1..3", "latest", "1.2.3.4"}) CHECK_FALSE(parseVersion(bad));
}

TEST_CASE("a GitHub release is read, drafts and odd tags are not") {
    using namespace fdl::update;
    nlohmann::json j = {{"tag_name", "v0.4.0"}, {"html_url", "https://github.com/o/r/releases/tag/v0.4.0"}, {"body", "notes"},
                        {"prerelease", false}, {"draft", false},
                        {"assets", {{{"name", "fdl-0.4.0-windows-x64-setup.exe"}, {"browser_download_url", "https://x/y.exe"}, {"size", 5}},
                                    {{"name", "fdl-0.4.0-linux-x86_64.tar.gz"}, {"browser_download_url", "https://x/y.tgz"}, {"size", 6}},
                                    {{"name", "evil"}, {"browser_download_url", "http://x/plain"}, {"size", 1}},
                                    {{"name", "SHA256SUMS"}, {"browser_download_url", "https://x/sums"}, {"size", 1}}}}};
    auto r = parseRelease(j);
    REQUIRE(r);
    CHECK(r->version == *parseVersion("0.4.0"));
    CHECK(r->assets.size() == 3);  // the plain-http asset is ignored
    REQUIRE(installerFor(*r, "windows-x64"));
    CHECK(installerFor(*r, "windows-x64")->url == "https://x/y.exe");
    CHECK(installerFor(*r, "linux-x86_64")->name == "fdl-0.4.0-linux-x86_64.tar.gz");
    CHECK_FALSE(installerFor(*r, "linux-arm64"));
    CHECK_FALSE(installerFor(*r, "macos-arm64"));
    j["draft"] = true;
    CHECK_FALSE(parseRelease(j));
    j["draft"] = false;
    j["tag_name"] = "nightly";
    CHECK_FALSE(parseRelease(j));
}

TEST_CASE("SHA256SUMS lookup and Ed25519 signatures") {
    using namespace fdl::update;
    const std::string hexA(64, 'a'), hexB = std::string(63, 'b') + "C";
    std::string sums = hexA + "  fdl-1.tar.gz\r\n" + hexB + " *fdl-1-setup.exe\nnot a line\n";
    CHECK(checksumFor(sums, "fdl-1.tar.gz") == hexA);
    CHECK(checksumFor(sums, "fdl-1-setup.exe") == std::string(63, 'b') + "c");  // lowercased, "*name" binary marker accepted
    CHECK_FALSE(checksumFor(sums, "fdl-2.tar.gz"));
    CHECK_FALSE(checksumFor(sums, "tar.gz"));  // a name is matched whole, not as a suffix

    EVP_PKEY* key = nullptr;
    EVP_PKEY_CTX* kc = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr);
    REQUIRE(kc);
    REQUIRE(EVP_PKEY_keygen_init(kc) == 1);
    REQUIRE(EVP_PKEY_keygen(kc, &key) == 1);
    unsigned char pub[32];
    std::size_t publen = sizeof pub;
    REQUIRE(EVP_PKEY_get_raw_public_key(key, pub, &publen) == 1);
    std::string pubHex;
    for (unsigned char c : pub) pubHex += "0123456789abcdef"[c >> 4], pubHex += "0123456789abcdef"[c & 15];
    unsigned char sig[64];
    std::size_t siglen = sizeof sig;
    EVP_MD_CTX* md = EVP_MD_CTX_new();
    REQUIRE(EVP_DigestSignInit(md, nullptr, nullptr, nullptr, key) == 1);
    REQUIRE(EVP_DigestSign(md, sig, &siglen, reinterpret_cast<const unsigned char*>(sums.data()), sums.size()) == 1);
    EVP_MD_CTX_free(md);
    EVP_PKEY_free(key);
    EVP_PKEY_CTX_free(kc);
    std::string signature(reinterpret_cast<char*>(sig), siglen);

    CHECK(verifySignature(sums, signature, pubHex));
    CHECK_FALSE(verifySignature(sums + " ", signature, pubHex));          // the text was changed
    std::string bad = signature;
    bad[5] = static_cast<char>(bad[5] ^ 1);
    CHECK_FALSE(verifySignature(sums, bad, pubHex));                      // the signature was changed
    CHECK_FALSE(verifySignature(sums, signature, std::string(64, '0')));  // another key
    CHECK_FALSE(verifySignature(sums, signature.substr(1), pubHex));      // wrong lengths and nonsense
    CHECK_FALSE(verifySignature(sums, signature, "zz"));
}
