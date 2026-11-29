#pragma once

#include "romm/input.hpp"

// Pairing this Switch with a RomM server, signing out, and changing servers (the ACCOUNT view).
// The pairing protocol itself lives in AccountController; this is the UI side of it.
namespace romm {

struct App;

// Advance pairing, and once a new credential arrives switch the app over to it.
void updateAccount(App& app);

void handleAccountAction(App& app, Action action);

// Minus from PLATFORMS, ERROR or DIAGNOSTICS: open the ACCOUNT view, dropping library requests
// that are still in flight. Not allowed while downloading, since the server could change.
void openAccountView(App& app);

} // namespace romm
