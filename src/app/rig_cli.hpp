#pragma once

#include <string>

/// Guitar rig (pedalboard, amp heads, cabinets) commands for freestudio-cli.
/// Returns the exit code, or -1 if cmd is not a rig command.
int rigCommand(const std::string& cmd, int argc, char** argv);
void rigUsage();
