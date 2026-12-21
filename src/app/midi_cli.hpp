#pragma once

#include <string>

/// Pad controller and MIDI commands for freestudio-cli.
/// Returns the exit code, or -1 if cmd is not a MIDI command.
int midiCliCommand(const std::string& cmd, int argc, char** argv);
void midiUsage();
