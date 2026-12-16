// FluxPlayer 核心规则回归测试的统一入口与断言。
//
// 只验证不依赖窗口、GL、音频设备与网络的核心逻辑；真实播放器路径由
// tests/integration 下的探针覆盖。新增测试文件时在 cases() 中登记。
#include "TestHarness.h"

#include <cstdio>
#include <vector>

namespace flux_test {
namespace {

struct Case {
    const char* name;
    void (*fn)();
};

std::vector<Case>& cases() {
    static std::vector<Case> v;
    return v;
}

}  // namespace

void addCase(const char* name, void (*fn)()) { cases().push_back({name, fn}); }

int& failures() {
    static int n = 0;
    return n;
}

const char*& currentCase() {
    static const char* name = "";
    return name;
}

}  // namespace flux_test

int main() {
    for (const auto& c : flux_test::cases()) {
        std::printf("RUN %s\n", c.name); std::fflush(stdout);
        flux_test::currentCase() = c.name;
        c.fn();
    }
    if (flux_test::failures() == 0) {
        std::printf("FluxPlayerCoreTests: %zu case(s) passed\n", flux_test::cases().size());
        return 0;
    }
    std::printf("FluxPlayerCoreTests: %d failure(s)\n", flux_test::failures());
    return 1;
}
