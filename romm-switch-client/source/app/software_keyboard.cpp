#include "romm/app/software_keyboard.hpp"

#include <switch.h>

#include <vector>

namespace romm {

bool promptForText(const char* header, const char* guide, std::string& text, size_t maxBytes) {
    SwkbdConfig keyboard;
    if (R_FAILED(swkbdCreate(&keyboard, 0))) {
        return false;
    }
    swkbdConfigMakePresetDefault(&keyboard);
    swkbdConfigSetHeaderText(&keyboard, header);
    swkbdConfigSetGuideText(&keyboard, guide);
    swkbdConfigSetInitialText(&keyboard, text.c_str());
    std::vector<char> entered(maxBytes, '\0');
    const Result result = swkbdShow(&keyboard, entered.data(), entered.size());
    swkbdClose(&keyboard);
    if (R_FAILED(result)) {
        return false;
    }
    text = entered.data();
    return true;
}

} // namespace romm
