#pragma once

#include <string>

/// Turntable vinyl control commands for freestudio-cli.
/// Returns the exit code, or -1 if cmd is not a vinyl command.
int vinylCommand(const std::string& cmd, int argc, char** argv);
void vinylUsage();
