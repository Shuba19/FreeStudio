#pragma once
#include <cstdio>
#include <cstdlib>

inline int g_failures = 0;
#define CHECK(expr)                                                              \
    do {                                                                         \
        if (!(expr)) {                                                           \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #expr); \
            ++g_failures;                                                        \
        }                                                                        \
    } while (0)
#define TEST_MAIN_END() return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE
