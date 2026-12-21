// beatloom-plugin-host: the only Beatloom process that loads third-party plugin code.
//   beatloom-plugin-host --scan <lv2|clap|vst3> <path>   list the plugins in one file or bundle
//   beatloom-plugin-host --sandbox                       host one plugin for the DAW (fds 3 and 4)
#include "beatloom/plugins/HostProcess.hpp"

#include <cstdio>
#include <string>

using namespace beatloom::plugins;

int main(int argc, char** argv)
{
    const std::string mode = argc > 1 ? argv[1] : "";
    if (mode == "--scan" && argc == 4) {
        auto format = parseFormat(argv[2]);
        if (!format) {
            std::fprintf(stderr, "unknown format %s\n", argv[2]);
            return 1;
        }
        return runScanHelper(*format, argv[3]);
    }
    if (mode == "--sandbox")
        return runSandboxHost();
    std::fputs("beatloom-plugin-host is started by Beatloom; it is not meant to be run by hand.\n"
               "usage: beatloom-plugin-host --scan <lv2|clap|vst3> <path>\n"
               "       beatloom-plugin-host --sandbox\n",
               stderr);
    return 1;
}
