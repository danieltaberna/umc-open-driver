#pragma once

#include <cstdio>
#include <vector>

namespace umc22::test {

struct Case {
    const char* name;
    void (*fn)();
};

std::vector<Case>& registry();
extern int failures;

struct Registrar {
    Registrar(const char* name, void (*fn)()) { registry().push_back({name, fn}); }
};

} // namespace umc22::test

#define TEST_CASE(name)                                                         \
    static void name();                                                         \
    static ::umc22::test::Registrar name##_registrar(#name, &name);             \
    static void name()

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::printf("    %s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
            ++::umc22::test::failures;                                          \
        }                                                                       \
    } while (0)

#define REQUIRE(cond)                                                           \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::printf("    %s:%d: REQUIRE(%s) failed\n", __FILE__, __LINE__, #cond); \
            ++::umc22::test::failures;                                          \
            return;                                                             \
        }                                                                       \
    } while (0)
