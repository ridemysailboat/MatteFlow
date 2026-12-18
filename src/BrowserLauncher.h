// MatteFlow: opens the matte browser window and waits for the user's pick.
#pragma once
#include <string>

namespace mf {

struct PickResult {
    bool launched = false;   // false: couldn't start the browser (see error)
    bool picked = false;     // false: user cancelled
    std::string matte;       // chosen id
    std::string error;
};

// Blocks like a modal dialog: Resolve's window is disabled until the browser closes.
PickResult pickMatte(const std::string& current);

// Pull "matte" out of the browser's tiny JSON result file. Exposed for tests.
bool parseMatteJson(const std::string& json, std::string& out);

} // namespace mf
