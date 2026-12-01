#include <cstdio>
#include <cstring>

#include "test.hpp"

int main(int argc, char** argv) {
    const char* filter = argc > 1 ? argv[1] : nullptr;
    int ran = 0;
    for (auto& c : wtest::registry()) {
        if (filter && !std::strstr(c.name, filter)) continue;
        int before = wtest::failures();
        std::printf("[ RUN  ] %s\n", c.name);
        std::fflush(stdout);
        c.fn();
        std::printf("[ %s ] %s\n", wtest::failures() == before ? " OK " : "FAIL", c.name);
        ran++;
    }
    std::printf("%d test(s), %d failure(s)\n", ran, wtest::failures());
    return wtest::failures() ? 1 : 0;
}
