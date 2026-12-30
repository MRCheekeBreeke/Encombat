#include "main.hpp"

#if defined(_WIN32)
  #include <windows.h>
  int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    auto a = enc::parseArgs(__argc, __argv);
    return enc::runClientApp(a);   // GUI subsystem: no Windows console window
  }
#else
  int main(int argc, char** argv) {
    auto a = enc::parseArgs(argc, argv);
    return enc::runClientApp(a);
  }
#endif
