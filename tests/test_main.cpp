#include "test.h"

#include <string>

std::vector<TestCase>& testRegistry() { static std::vector<TestCase> r; return r; }
int g_failures = 0;

bool writeSyntheticDisc(const std::string& dir);

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--write-synthetic-disc") return writeSyntheticDisc(argv[2]) ? 0 : 1;
    for (auto& t : testRegistry()) {
        int before = g_failures;
        t.fn();
        std::printf("%s %s\n", g_failures == before ? "PASS" : "FAIL", t.name);
    }
    std::printf("%d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
