#pragma once

namespace cse::botbrain::navtool {

// Audits a map's navigation against recordings of people: the command line
// after "audit". Prints what it finds or what is wrong; false on failure.
bool RunAudit(int argc, char **argv);

} // namespace cse::botbrain::navtool
