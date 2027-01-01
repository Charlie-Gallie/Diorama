#pragma once

// Breaking, placing and picking blocks.

#include "solar/world/World.hpp"

namespace building
{
void Initialize();

// Does what the player asked for this tick, and outlines the block it would be done to.
// The settings say how big the character is, as no block can be placed inside it.
void Update(solar::world::Entity in_character, const solar::world::CharacterSettings& in_settings);
}
