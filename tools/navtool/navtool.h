#pragma once

namespace cse::botbrain::navtool {

// Runs the tool's command line; returns the process's exit code, 0 or 1.
int RunNavTool(int argc, char **argv);

} // namespace cse::botbrain::navtool
