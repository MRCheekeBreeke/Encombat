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
    bool useSoftware = true;   // default: CPU rasteriser + GDI presentation (no GL loader required)
    bool useGL = false;        // --gl opts into the OpenGL 3.3 path
};
LaunchArgs parseArgs(int argc, char** argv);
int runClientApp(const LaunchArgs& a);
int runDedicatedServer(const LaunchArgs& a);
}
