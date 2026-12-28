#pragma once

// A deliberately small test harness: no dependencies, so the same tests build anywhere the engine does.

#include <cmath>
#include <functional>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace lptest {

struct TestCase {
    const char* name;
    std::function<void()> body;
};
std::vector<TestCase>& registry();

struct Registration {
    Registration(const char* name, std::function<void()> body) { registry().push_back({name, std::move(body)}); }
};

/// Records a failure in the running test; the test continues.
void fail(const char* file, int line, const std::string& message);

/// Thrown by REQUIRE to abandon a test that cannot usefully continue.
struct Abort {};

/// Thrown by SKIP, with the reason. Skips are reported, never silent.
struct Skipped {
    std::string reason;
};

template <class T>
std::string show(const T& value) {
    if constexpr (requires(std::ostringstream& s) { s << value; }) {
        std::ostringstream s;
        s.precision(10);
        s << value;
        return s.str();
    } else if constexpr (std::is_enum_v<T>) {
        return "enum " + std::to_string(static_cast<long long>(value));
    } else {
        return "(value)";
    }
}

template <class A, class B>
bool checkEqual(const A& actual, const B& expected, const char* a, const char* b, const char* file, int line) {
    if (actual == expected) return true;
    fail(file, line, std::string(a) + " == " + b + "\n      actual:   " + show(actual) + "\n      expected: " + show(expected));
    return false;
}

inline bool checkNear(double actual, double expected, double tolerance, const char* a, const char* file, int line) {
    if (std::fabs(actual - expected) <= tolerance) return true;
    fail(file, line, std::string(a) + "\n      actual:   " + show(actual) + "\n      expected: " + show(expected) + " +/- " + show(tolerance));
    return false;
}

}  // namespace lptest

#define LPTEST_CAT2(a, b) a##b
#define LPTEST_CAT(a, b) LPTEST_CAT2(a, b)
#define TEST(name)                                                                              \
    static void name();                                                                         \
    static const ::lptest::Registration LPTEST_CAT(name, _registration){#name, name};           \
    static void name()

#define CHECK(condition)                                                                        \
    do {                                                                                        \
        if (!(condition)) ::lptest::fail(__FILE__, __LINE__, #condition);                       \
    } while (0)
#define REQUIRE(condition)                                                                      \
    do {                                                                                        \
        if (!(condition)) {                                                                     \
            ::lptest::fail(__FILE__, __LINE__, #condition);                                     \
            throw ::lptest::Abort{};                                                            \
        }                                                                                       \
    } while (0)
#define CHECK_EQ(actual, expected) ::lptest::checkEqual((actual), (expected), #actual, #expected, __FILE__, __LINE__)
#define CHECK_NEAR(actual, expected, tolerance) \
    ::lptest::checkNear((actual), (expected), (tolerance), #actual, __FILE__, __LINE__)
#define SKIP(reason) throw ::lptest::Skipped{reason}
