#pragma once

#include "solar/core/DVec3.hpp"
#include "solar/world/World.hpp"
#include "world/CharacterMotor.hpp"

namespace solar::world
{
	class EntityStore;
	class Terrain;
}

namespace solar
{
	// The one local player: an entity drawn as the figure, walked through the terrain by the character
	// motor. A stand-in like DebugClient, until there are players joining a server and a module deciding
	// how they move
	class Player
	{
	public:
		// Spawns the player the first tick there is ground to stand it on, then moves it by the command
		void Tick(world::EntityStore& inout_entities, const world::Terrain& in_terrain, const world::CharacterCommand& in_command, double in_deltaTime);

		bool IsSpawned() const { return entity.IsValid(); }

		// Blended between its last two ticks, as the entity itself is drawn
		DVec3 GetDrawnPosition(float in_alpha) const { return Lerp(previousPosition, state.position, in_alpha); }

	private:
		void Spawn(world::EntityStore& inout_entities, const world::Terrain& in_terrain);

		world::Entity entity;
		world::CharacterState state;
		world::CharacterShape shape;
		DVec3 previousPosition;

		// Which way it faces, in radians, turned towards where it is going rather than snapped
		float facing = 0.0f;
	};
}
