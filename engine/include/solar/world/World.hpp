#pragma once

// Entities, as game code and modules see them. Every function here is in the module API, so a module
// calls exactly what engine code calls.
//
// Changes to what exists are queued to the end of the tick: an entity Spawn returns can be set up at
// once, but other code first sees it on the next tick, and one that is destroyed stays alive until the
// tick ends. Writes to an entity's values take effect immediately. Using an entity that no longer
// exists does nothing and reads give defaults, since another mod destroying yours is normal - check
// IsAlive where it matters

#include "solar/core/DVec3.hpp"
#include "solar/core/Quat.hpp"

#include <cstdint>
#include <string_view>

namespace solar::world
{
	// A handle to an entity, never a pointer, so it stays safe to hold after the entity has gone.
	// It is the slot the entity lives in plus how many times that slot has been reused, so a handle
	// to something destroyed never reaches whatever takes its place. The default is no entity
	struct Entity
	{
		uint64_t value = 0;

		bool IsValid() const { return value != 0; }
		bool operator==(const Entity&) const = default;
	};

	// Where an entity is, which way it faces and how big it is. The position is the centre of the
	// model's base, since things stand on the ground. Scale is uniform only, because a voxel stretched
	// on one axis is no longer a cube
	struct Transform
	{
		DVec3 position;
		Quat rotation;
		float scale = 1.0f;
	};

	// Creates an entity with no model at the origin. Returns an invalid entity if the caller has
	// spawned too many this tick
	Entity Spawn();

	// Takes effect at the end of the tick
	void Destroy(Entity in_entity);

	bool IsAlive(Entity in_entity);

	// The engine draws an entity between its last two ticks, so a move here is shown smoothly. A
	// transform holding NaN or infinity is ignored, and a module passing one is stopped before it gets here
	void SetTransform(Entity in_entity, const Transform& in_transform);
	Transform GetTransform(Entity in_entity);

	// Moves an entity without drawing the journey, for anything that should jump rather than slide
	void Teleport(Entity in_entity, const Transform& in_transform);

	// Models are found by name, such as "base:menger". A name nothing has loaded draws nothing
	void SetModel(Entity in_entity, std::string_view in_name);
}
