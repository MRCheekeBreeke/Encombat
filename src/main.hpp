#pragma once
#include <string>
#include <cstdint>
namespace enc {
struct LaunchArgs {
    std::string dataDir = "data";
    std::string execCmd;
    uint16_t port = 27015;
    bool headless = false;
    bool noScreenshot = false;
};
LaunchArgs parseArgs(int argc, char** argv);
int runClientApp(const LaunchArgs& a);
int runDedicatedServer(const LaunchArgs& a);
}
