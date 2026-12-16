// 轻量断言宏：避免引入外部测试框架，保持与项目零额外依赖的构建习惯。
#pragma once

#include <cstdio>
#include <string>

namespace flux_test {
void addCase(const char* name, void (*fn)());
int& failures();
const char*& currentCase();
}  // namespace flux_test

/// 定义一个测试用例：TEST(名称) { ... }
#define TEST(name)                                                       \
    static void name();                                                  \
    namespace {                                                          \
    struct name##_registrar {                                            \
        name##_registrar() { flux_test::addCase(#name, &name); }         \
    } name##_instance;                                                   \
    }                                                                    \
    static void name()

#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond)) {                                                               \
            ++flux_test::failures();                                                 \
            std::printf("FAIL [%s] %s:%d: %s\n", flux_test::currentCase(), __FILE__, \
                        __LINE__, #cond);                                            \
        }                                                                            \
    } while (0)

#define CHECK_NEAR(actual, expected, tol)                                                \
    do {                                                                                 \
        const double a_ = (actual), e_ = (expected), t_ = (tol);                         \
        if (!(a_ - e_ <= t_ && e_ - a_ <= t_)) {                                         \
            ++flux_test::failures();                                                     \
            std::printf("FAIL [%s] %s:%d: %s=%f expected %f±%f\n",                       \
                        flux_test::currentCase(), __FILE__, __LINE__, #actual, a_, e_, t_); \
        }                                                                                \
    } while (0)
