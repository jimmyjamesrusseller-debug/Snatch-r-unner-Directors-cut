#include "test.h"

std::vector<TestCase>& testRegistry() { static std::vector<TestCase> r; return r; }
int g_failures = 0;

int main() {
    for (auto& t : testRegistry()) {
        int before = g_failures;
        t.fn();
        std::printf("%s %s\n", g_failures == before ? "PASS" : "FAIL", t.name);
    }
    std::printf("%d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
