#pragma once
// Minimal test harness: TEST registers a case, test_main.cpp runs them all.
// A failed CHECK ends its test case so one broken assumption does not flood
// the log; the remaining cases still run.

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

namespace test {

struct TestCase {
    const char* name;
    void (*fn)();
};

inline std::vector<TestCase>& Registry() {
    static std::vector<TestCase> tests;
    return tests;
}

inline int& FailureCount() {
    static int count = 0;
    return count;
}

inline const char*& CurrentTest() {
    static const char* name = "";
    return name;
}

inline void RecordFailure(const char* file, int line, const std::string& message) {
    ++FailureCount();
    std::printf("%s:%d: [%s] %s\n", file, line, CurrentTest(), message.c_str());
}

template <typename T>
inline std::string ToString(const T& value) {
    std::ostringstream os;
    os << value;
    return os.str();
}

// Assertion helpers evaluate their operands at the call site, so a caller
// variable named like a macro temporary cannot shadow the expression checked.
inline bool CheckTrue(bool value, const char* file, int line, const char* expr) {
    if (value) {
        return true;
    }
    RecordFailure(file, line, std::string("CHECK failed: ") + expr);
    return false;
}

template <typename A, typename B>
inline bool CheckEq(const A& a, const B& b, const char* file, int line,
                    const char* aexpr, const char* bexpr) {
    if (a == b) {
        return true;
    }
    RecordFailure(file, line,
                  std::string("CHECK_EQ failed: ") + aexpr + " == " + bexpr +
                      " (" + ToString(a) + " vs " + ToString(b) + ")");
    return false;
}

inline bool CheckNear(double a, double b, double eps, const char* file, int line,
                      const char* aexpr, const char* bexpr) {
    if (std::fabs(a - b) <= eps) {
        return true;
    }
    RecordFailure(file, line,
                  std::string("CHECK_NEAR failed: ") + aexpr + " vs " + bexpr +
                      ", diff=" + ToString(std::fabs(a - b)) + " > " +
                      ToString(eps));
    return false;
}

inline int RunAll() {
    std::size_t failed = 0;
    for (const TestCase& test : Registry()) {
        const int before = FailureCount();
        CurrentTest() = test.name;
        test.fn();
        if (FailureCount() == before) {
            std::printf("[PASS] %s\n", test.name);
        } else {
            std::printf("[FAIL] %s\n", test.name);
            ++failed;
        }
    }
    std::printf("%zu test(s), %zu failed\n", Registry().size(), failed);
    return failed == 0 ? 0 : 1;
}

struct Registrar {
    Registrar(const char* name, void (*fn)()) { Registry().push_back({name, fn}); }
};

} // namespace test

#define TEST(name)                                                   \
    static void test_##name();                                       \
    static ::test::Registrar test_registrar_##name(#name, test_##name); \
    static void test_##name()

#define CHECK(cond)                                                  \
    do {                                                             \
        if (!::test::CheckTrue(static_cast<bool>(cond), __FILE__,    \
                               __LINE__, #cond)) {                   \
            return;                                                  \
        }                                                            \
    } while (0)

#define CHECK_EQ(a, b)                                               \
    do {                                                             \
        if (!::test::CheckEq((a), (b), __FILE__, __LINE__, #a, #b)) { \
            return;                                                  \
        }                                                            \
    } while (0)

#define CHECK_NEAR(a, b, eps)                                             \
    do {                                                                  \
        if (!::test::CheckNear((a), (b), (eps), __FILE__, __LINE__, #a,   \
                               #b)) {                                     \
            return;                                                       \
        }                                                                 \
    } while (0)
