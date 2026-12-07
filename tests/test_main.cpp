// Minimal dependency-free test runner.
#include "test.h"

#include <cstdio>

namespace umc22::test {

std::vector<Case>& registry() {
    static std::vector<Case> cases;
    return cases;
}

int failures = 0;

} // namespace umc22::test

int main() {
    using namespace umc22::test;
    int failedCases = 0;
    for (const auto& c : registry()) {
        const int before = failures;
        c.fn();
        const bool ok = failures == before;
        failedCases += ok ? 0 : 1;
        std::printf("[%s] %s\n", ok ? " ok " : "FAIL", c.name);
    }
    std::printf("\n%zu cases, %d failed\n", registry().size(), failedCases);
    return failedCases ? 1 : 0;
}
