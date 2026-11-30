#pragma once

#include "romm/input.hpp"

// The Settings screen (ZR on the platform list): moving through the rows, changing a value,
// applying it at once and saving it to config.json.
namespace romm {

struct App;

void openSettings(App& app);
// D-pad Left/Right and A change the selected setting; B returns. True when the action was used.
bool onSettingsAction(App& app, Action action);
// D-pad Up/Down.
void moveSettingsCursor(App& app, int delta);

} // namespace romm
