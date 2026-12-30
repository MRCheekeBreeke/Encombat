#include "main.hpp"
int main(int argc, char** argv) {
    auto a = enc::parseArgs(argc, argv);
    return enc::runDedicatedServer(a);
}
