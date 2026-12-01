#pragma once

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace wtest {

struct Case {
    const char* name;
    std::function<void()> fn;
};

inline std::vector<Case>& registry() {
    static std::vector<Case> r;
    return r;
}

inline int& failures() {
    static int f = 0;
    return f;
}

struct Registrar {
    Registrar(const char* name, std::function<void()> fn) { registry().push_back({name, std::move(fn)}); }
};

} // namespace wtest

#define TEST(name)                                                  \
    static void test_##name();                                      \
    static wtest::Registrar reg_##name(#name, test_##name);         \
    static void test_##name()

#define CHECK(cond)                                                                   \
    do {                                                                              \
        if (!(cond)) {                                                                \
            std::printf("    CHECK FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            wtest::failures()++;                                                      \
        }                                                                             \
    } while (0)

#define CHECK_EQ(a, b)                                                                              \
    do {                                                                                            \
        auto&& _a = (a);                                                                            \
        auto&& _b = (b);                                                                            \
        if (!(_a == _b)) {                                                                          \
            std::printf("    CHECK_EQ FAILED %s:%d: %s == %s\n", __FILE__, __LINE__, #a, #b);       \
            wtest::failures()++;                                                                    \
        }                                                                                           \
    } while (0)
