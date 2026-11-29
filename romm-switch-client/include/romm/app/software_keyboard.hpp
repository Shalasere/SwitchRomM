#pragma once

#include <cstddef>
#include <string>

namespace romm {

// Show the system keyboard, starting from `text`. On confirm, stores the entry in `text` and
// returns true; returns false (leaving `text` alone) if the user cancels or the applet fails.
// `maxBytes` bounds the UTF-8 result, including the terminator.
bool promptForText(const char* header, const char* guide, std::string& text, size_t maxBytes);

} // namespace romm
