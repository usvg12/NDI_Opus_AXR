#include "tests/testing.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <ratio>

namespace lptest {
namespace {
int failuresInTest = 0;
}

std::vector<TestCase>& registry() {
    static std::vector<TestCase> tests;
    return tests;
}

void fail(const char* file, int line, const std::string& message) {
    ++failuresInTest;
    // A broken loop can fail thousands of times; the first few say everything.
    if (failuresInTest <= 8) std::printf("    %s:%d: %s\n", file, line, message.c_str());
    if (failuresInTest == 9) std::printf("    ... further failures in this test not shown\n");
}

}  // namespace lptest

/// Usage: <binary> [substring...]   Runs the tests whose names contain any of the substrings, or all of them.
int main(int argc, char** argv) {
    using namespace lptest;
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    int passed = 0, failed = 0, skipped = 0;
    std::vector<std::string> notes;
    for (const TestCase& test : registry()) {
        bool selected = argc < 2;
        for (int i = 1; i < argc; ++i) selected = selected || std::strstr(test.name, argv[i]);
        if (!selected) continue;

        failuresInTest = 0;
        std::string skipReason;
        const auto start = std::chrono::steady_clock::now();
        try {
            test.body();
        } catch (const Abort&) {
        } catch (const Skipped& s) {
            skipReason = s.reason;
        } catch (const std::exception& e) {
            fail(test.name, 0, std::string("uncaught exception: ") + e.what());
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        if (!skipReason.empty() && failuresInTest == 0) {
            ++skipped;
            std::printf("SKIP  %s: %s\n", test.name, skipReason.c_str());
        } else if (failuresInTest) {
            ++failed;
            notes.push_back(test.name);
            std::printf("FAIL  %s (%.0f ms)\n", test.name, ms);
        } else {
            ++passed;
            std::printf("ok    %s (%.0f ms)\n", test.name, ms);
        }
    }
    std::printf("\n%d passed, %d failed, %d skipped\n", passed, failed, skipped);
    for (const std::string& name : notes) std::printf("  failed: %s\n", name.c_str());
    std::fflush(stdout);
    return failed || passed + skipped == 0 ? 1 : 0;
}
