// Desktop build of the hardware-test agent. Lets the whole hardware workflow (orchestrator + agent protocol) be
// rehearsed without a console, and is what CI runs:
//   wiistero_hwtest_agent --host 127.0.0.1 --port 7777
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

#include "agent.hpp"

static std::string arg(int argc, char** argv, const char* name, const char* def = "") {
    for (int i = 1; i + 1 < argc; i++)
        if (!std::strcmp(argv[i], name)) return argv[i + 1];
    return def;
}

int main(int argc, char** argv) {
    wiistero_test::AgentHooks hooks;
    hooks.log = [](const std::string& s) {
        std::printf("%s\n", s.c_str());
        std::fflush(stdout);
    };
    const char* ms = std::getenv("WIISTERO_UPDATE_MS");
    hooks.updateMs = ms ? std::atoi(ms) : 5;

    std::string ca;
    std::string caPath = arg(argc, argv, "--ca-file");
    if (!caPath.empty()) {
        std::ifstream f(caPath, std::ios::binary);
        ca.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    wiistero_test::Agent agent(hooks);
    return agent.run(arg(argc, argv, "--host", "127.0.0.1"), static_cast<uint16_t>(std::atoi(arg(argc, argv, "--port", "7777").c_str())), ca);
}
