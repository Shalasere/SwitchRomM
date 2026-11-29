#pragma once
#include "romm/account_model.hpp"
#include <SDL2/SDL.h>
#include <functional>

namespace romm {
using TextPainter = std::function<void(int, int, const std::string&, SDL_Color, int)>;
void drawAccountScreen(SDL_Renderer* renderer, const AccountSnapshot& account, const TextPainter& text);
} // namespace romm
