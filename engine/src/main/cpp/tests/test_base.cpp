#include <atomic>
#include <chrono>
#include <clocale>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "core/base/checked_file.h"
#include "core/base/clock.h"
#include "core/base/json.h"
#include "core/base/unicode.h"
#include "core/base/stats.h"
#include "core/base/worker.h"
#include "core/ndi/ndi_config.h"
#include "core/ndi/xml_scan.h"
#include "tests/testing.h"

using namespace lp;

TEST(json_nests_and_separates) {
    JsonWriter j;
    j.beginObject().field("a", 1).key("b").beginArray().value("x").value(true).beginObject().endObject().endArray();
    j.field("c", 2.5).endObject();
    CHECK_EQ(j.str(), std::string(R"({"a":1,"b":["x",true,{}],"c":2.5})"));
}

TEST(json_escapes_everything_unsafe) {
    JsonWriter j;
    j.value(std::string_view("q\" b\\ n\n t\t \x01 caf\xC3\xA9", 19));
    CHECK_EQ(j.str(), std::string("\"q\\\" b\\\\ n\\n t\\t \\u0001 caf\xC3\xA9\""));
}

TEST(json_replaces_invalid_utf8) {
    for (const char* bad : {"\xFF", "\xC0\x80", "\xE0\x80\x80", "\xED\xA0\x80", "\xF5\x80\x80\x80", "\xC3"}) {
        JsonWriter j;
        j.value(bad);
        CHECK(j.str().find("\xEF\xBF\xBD") != std::string::npos);
        for (std::size_t i = 0; i < j.str().size();) {
            const std::size_t n = utf8SequenceLength(std::string_view(j.str()).substr(i));
            REQUIRE(n > 0);
            i += n;
        }
    }
}

TEST(json_non_finite_numbers_become_null) {
    JsonWriter j;
    j.beginArray().value(std::nan("")).value(1.0 / 0.0).value(-0.5).endArray();
    CHECK_EQ(j.str(), std::string("[null,null,-0.5]"));
}

TEST(json_numbers_are_the_same_in_every_country) {
    const std::string before = std::setlocale(LC_ALL, nullptr);
    bool comma = false;
    for (const char* country : {"de_DE.UTF-8", "tr_TR.UTF-8", "fr_FR.UTF-8"}) {
        comma = comma || (std::setlocale(LC_ALL, country) && std::localeconv()->decimal_point == std::string(","));
    }
    JsonWriter j;
    j.beginArray().value(2.5).value(-1234.5678).value(1e-7).value(59.94).value(1e9).value(3.0).endArray();
    std::setlocale(LC_ALL, before.c_str());
    CHECK_EQ(j.str(), std::string("[2.5,-1234.57,1e-07,59.94,1e+09,3]"));
    if (!comma) SKIP("no language with a decimal comma is installed here");
}

TEST(xml_finds_nested_elements_and_decodes_entities) {
    const auto e = findXmlElement(R"(<?xml version="1.0"?><!-- <a x="no"/> --><g><a x='1 &lt; 2 &amp; &#65;&#x42;' y = "2"/></g>)", "a");
    REQUIRE(e.has_value());
    CHECK_EQ(e->get("x"), std::string("1 < 2 & AB"));
    CHECK_EQ(e->get("y"), std::string("2"));
    CHECK_EQ(e->get("z", "none"), std::string("none"));
}

TEST(xml_survives_malformed_input) {
    const std::string samples[] = {
        "", "<", "<a", "<a ", "<a b", "<a b=", "<a b='", "<a b=\"unclosed>", "<<<>>>", "</", "<!--", "<![CDATA[", "<a b=c>",
        "<a & b='1'/>", "<a b='&bogus; &#xFFFFFFFF; &#0; &'/>", std::string("<a\0b='1'/>", 11), "<a><b c='1'", "<é ü='1'/>",
    };
    for (const std::string& s : samples) {
        scanXml(s, [](const XmlElement&) { return true; });
        // Every truncation must be survivable too, since frames can be cut short.
        for (std::size_t n = 0; n < s.size(); ++n) scanXml(std::string_view(s).substr(0, n), [](const XmlElement&) { return true; });
    }
    const auto e = findXmlElement("<bad <ndi_x v='7'/>", "ndi_x");
    REQUIRE(e.has_value());
    CHECK_EQ(e->get("v"), std::string("7"));
}

TEST(xml_decodes_characters_of_every_length) {
    const auto decoded = [](const std::string& text) { return findXmlElement("<a b=\"" + text + "\"/>", "a")->get("b"); };
    CHECK_EQ(decoded("&#233;&#xE9;&#xe9;"), std::string("\u00E9\u00E9\u00E9"));  // Two bytes in UTF-8.
    CHECK_EQ(decoded("&#8364;&#x20aC;"), std::string("\u20AC\u20AC"));             // Three.
    CHECK_EQ(decoded("&#128247;&#x1F4F7;&#x010FFFF;"), std::string("\U0001F4F7\U0001F4F7\U0010FFFF"));  // Four.
    for (const char* noCharacter : {"&#xD800;", "&#x110000;", "&#0;"}) CHECK_EQ(decoded(noCharacter), std::string("\uFFFD"));
    for (const std::string text : {"&#;", "&#x;", "&#xZ;", "&#-1;", "&nbsp;", "&;", "&", "a & b", "&&amp"}) CHECK_EQ(decoded(text), text);
}

TEST(xml_takes_no_longer_than_its_length_explains) {
    for (const char* piece : {"&", "&#", "<", "<a ", "a='", "<!", "<!--", "]]>"}) {
        std::string text = "<a b=\"";
        while (text.size() < 2'000'000) text += piece;
        const int64_t start = nowNs();
        scanXml(text, [](const XmlElement&) { return true; });
        scanXml(text + "\"/>", [](const XmlElement&) { return true; });
        CHECK(nowNs() - start < 5 * kNsPerSec);  // Hours, if every character meant going through all of the text.
    }
}

TEST(xml_escape_round_trips) {
    const std::string text = "a & b < \"c\" > 'd'";
    const auto e = findXmlElement("<t v=\"" + escapeXml(text) + "\"/>", "t");
    REQUIRE(e.has_value());
    CHECK_EQ(e->get("v"), text);
}

TEST(host_lists_are_normalised) {
    CHECK_EQ(normalizeHostList(" 10.0.0.1 ; 10.0.0.2,\n,cam-3.local:5961, "), std::string("10.0.0.1,10.0.0.2,cam-3.local:5961"));
    CHECK_EQ(normalizeHostList("\"}{"), std::string(""));
}

TEST(groups_may_have_spaces_in_their_names) {
    CHECK_EQ(normalizeGroupList("cameras,studio 1,10am show"), std::string("cameras,studio 1,10am show"));  // NDI's own example.
    CHECK_EQ(normalizeGroupList("  cameras , studio 1\t,\r\n,Küche\n"), std::string("cameras,studio 1,Küche"));
    CHECK_EQ(normalizeGroupList(" , ,\n"), std::string(""));
}

TEST(ndi_config_disables_multicast_by_default) {
    NdiNetworkConfig c;
    c.discoveryServers = "10.1.1.1";
    c.groups = "Stage \"A\" , ";
    CHECK_EQ(toNdiConfigJson(c),
             std::string(R"({"ndi":{"networks":{"ips":"","discovery":"10.1.1.1"},"groups":{"recv":"Stage \"A\""},)"
                         R"("multicast":{"recv":{"enable":false}}}})"));
}

TEST(checked_files_are_whole_or_not_there) {
    std::string directory = (std::filesystem::temp_directory_path() / "lumaport-XXXXXX").string();
    REQUIRE(mkdtemp(directory.data()) != nullptr);
    const std::string path = directory + "/file";
    CHECK(loadChecked(path).empty());
    CHECK(!saveChecked(directory + "/nowhere/file", {'x'}));

    // Several writers and a reader at once. Everybody writes something of their own.
    std::atomic<int> writing{4};
    std::vector<std::thread> writers;
    for (int i = 0; i < 4; ++i) {
        writers.emplace_back([&, i] {
            for (int k = 0; k < 100; ++k) CHECK(saveChecked(path, std::vector<char>(static_cast<std::size_t>(20000 * (i + 1)), static_cast<char>('a' + i))));
            --writing;
        });
    }
    int read = 0;
    while (writing > 0 || read == 0) {
        const std::vector<char> data = loadChecked(path);
        if (data.empty()) {
            CHECK_EQ(read, 0);  // Once there is a file, there always is one.
            continue;
        }
        ++read;
        CHECK_EQ(data.size(), static_cast<std::size_t>(20000 * (data.front() - 'a' + 1)));
        CHECK_EQ(data.front(), data.back());
    }
    for (std::thread& writer : writers) writer.join();
    CHECK_EQ(std::distance(std::filesystem::directory_iterator(directory), {}), std::ptrdiff_t{1});  // Nothing is left behind.

    // Damage of any kind, anywhere.
    const std::vector<char> good = {'s', 'h', 'a', 'd', 'e', 'r', 's'};
    REQUIRE(saveChecked(path, good));
    CHECK(loadChecked(path) == good);
    const auto size = std::filesystem::file_size(path);
    for (std::uintmax_t at = 0; at < size; ++at) {
        REQUIRE(saveChecked(path, good));
        std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary);
        file.seekg(static_cast<std::streamoff>(at));
        const int before = file.get();
        file.seekp(static_cast<std::streamoff>(at));
        file.put(static_cast<char>(before ^ 1));
        file.close();
        CHECK(loadChecked(path).empty());
        std::filesystem::resize_file(path, at);
        CHECK(loadChecked(path).empty());
    }
    std::filesystem::remove_all(directory);
}

TEST(sample_window_percentiles) {
    SampleWindow w;
    CHECK_EQ(w.summarize().count, 0);
    for (int i = 0; i < 1000; ++i) w.add(i % 100);  // Only the last 256 count.
    const auto s = w.summarize();
    CHECK_EQ(s.count, 256);
    CHECK_NEAR(s.p50, 50, 12);
    CHECK_NEAR(s.max, 99, 0);
    CHECK(s.p50 <= s.p95 && s.p95 <= s.p99 && s.p99 <= s.max);
}

TEST(rate_meter_measures_and_goes_quiet) {
    RateMeter m;
    int64_t t = 1'000'000'000;
    for (int i = 0; i < 100; ++i) m.tick(t += 16'683'333);
    CHECK_NEAR(m.perSecond(t), 59.94, 0.01);
    CHECK_EQ(m.perSecond(t + 2 * kNsPerSec), 0.0);
    // Some sources only send when something changes.
    m.tick(t += 4 * kNsPerSec);
    CHECK_NEAR(m.perSecond(t), 0.25, 0.001);
    CHECK_NEAR(m.perSecond(t + 7 * kNsPerSec), 0.25, 0.001);
    CHECK_EQ(m.perSecond(t + 9 * kNsPerSec), 0.0);
    m.tick(t += 10'000'000);
    CHECK_NEAR(m.perSecond(t), 100, 0.01);
}

TEST(worker_wakes_promptly_when_stopped) {
    Worker w;
    std::atomic<bool> entered{false};
    w.start("sleeper", ThreadRole::Normal, [&] {
        entered = true;
        w.sleepFor(std::chrono::seconds(30));
    });
    while (!entered) std::this_thread::yield();
    const int64_t start = nowNs();
    w.stop();
    CHECK(nowNs() - start < 2 * kNsPerSec);
    w.stop();  // Harmless twice.
}

TEST(unicode_survives_the_trip_to_java_and_back) {
    // The camera emoji needs a surrogate pair in UTF-16 and four bytes in UTF-8.
    const std::string text = "Caf\xC3\xA9 \xE6\x9C\xAC \xF0\x9F\x8E\xA5";
    const std::u16string units = utf8ToUtf16(text);
    CHECK(units == u"Caf\u00E9 \u672C \xD83C\xDFA5");
    CHECK_EQ(utf16ToUtf8(units), text);
    // Damage is replaced, never passed on, and never swallows what follows it.
    CHECK(utf8ToUtf16("a\xFF" "b\xC3") == u"a\uFFFD" u"b\uFFFD");
    const char16_t lone[] = {u'a', 0xD83C, u'b', 0xDFA5};
    CHECK_EQ(utf16ToUtf8(std::u16string_view(lone, 4)), "a\xEF\xBF\xBD" "b\xEF\xBF\xBD");
    CHECK(utf8ToUtf16("").empty());
}
