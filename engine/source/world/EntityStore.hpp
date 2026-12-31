#pragma once

#include "solar/world/World.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace solar::world
{
	// Who spawned an entity: the engine, or one run of one module. A rebuilt module is a new run, so
	// the entities of the build it replaces can be told apart from its own and destroyed
	using OwnerId = uint32_t;
	inline constexpr OwnerId engineOwner = 0;

	// A model name, held as a number so an entity does not carry a string. Zero is no model
	using ModelId = uint32_t;
	inline constexpr ModelId noModel = 0;

	Transform Interpolate(const Transform& in_from, const Transform& in_to, float in_alpha);

	// Everything about an entity that somebody drawing it has to know
	struct EntityState
	{
		Entity entity;
		Transform transform;
		ModelId model = noModel;

		// How many times it has been moved without drawing the journey, so that one of those can be told from a long step
		uint32_t teleports = 0;

		// Every AddClimb added up, so that the difference is what it has climbed since
		double climbed = 0.0;

		bool operator==(const EntityState&) const = default;
	};

	struct ModelName
	{
		ModelId model = noModel;
		std::string name;
	};

	// What has happened since some tick. Each is what it is now, however many times it has changed
	struct EntityChanges
	{
		std::vector<ModelName> models;
		std::vector<EntityState> changed;
		std::vector<Entity> destroyed;
	};

	// Every entity, in one array of slots. Deliberately simple: what is fixed is the interface in
	// solar/world/World.hpp, so the storage behind it can be replaced without callers noticing
	class EntityStore
	{
	public:
		EntityStore();

		EntityStore(const EntityStore&) = delete;
		EntityStore& operator=(const EntityStore&) = delete;

		[[nodiscard]] OwnerId AddOwner(std::string_view in_name);

		// For telling somebody whose mistake something was
		const std::string& GetOwnerName(OwnerId in_owner) const { return owners[in_owner].name; }

		Entity Spawn(OwnerId in_owner);
		void Destroy(Entity in_entity);
		bool IsAlive(Entity in_entity) const;

		// Queues every entity the owner spawned to be destroyed at the end of the tick
		void DestroyOwnedBy(OwnerId in_owner);

		void SetTransform(Entity in_entity, const Transform& in_transform);
		Transform GetTransform(Entity in_entity) const;
		void Teleport(Entity in_entity, const Transform& in_transform);

		void SetModel(Entity in_entity, ModelId in_model);
		[[nodiscard]] ModelId FindOrAddModel(std::string_view in_name);
		std::string_view GetModelName(ModelId in_model) const;

		// What the engine keeps between ticks for an entity moved as a character. Defaults for one that is not
		CharacterState GetCharacterState(Entity in_entity) const;
		void SetCharacterState(Entity in_entity, const CharacterState& in_state);

		// It has just stepped onto something this much higher, or lower if negative. It is there at once, and only drawn catching
		// up, as a whole block in one tick is a jolt
		void AddClimb(Entity in_entity, double in_height);

		// Where an entity is at the moment being drawn, blended between its last two ticks. False if it is not alive
		bool GetDrawnTransform(Entity in_entity, float in_alpha, Transform& out_transform) const;

		int GetAliveCount() const;

		// Before anything runs in a tick, so what each entity was at the end of the last one is kept
		// to draw from
		void BeginTick();

		// Everything that has changed in the ticks after in_tick, up to the last one that ended. All there is if that is zero
		void CollectChanges(uint64_t in_tick, EntityChanges& out_changes) const;

		// What was destroyed is remembered for CollectChanges, until nobody will ask about in_tick or before it any more
		void ForgetDestroyed(uint64_t in_tick);

		// How many ticks have ended
		uint64_t GetTick() const { return tick - 1; }

		// Applies what was queued during the tick, destroys first and then spawns, each in the order
		// they were asked for
		void EndTick();

		// Calls in_function(entity, transform, model) for every entity that has a model and has been seen by a
		// tick, with the transform blended between its last two ticks by in_alpha and lowered by what is left of a climb
		template <typename Function>
		void ForEachDrawn(float in_alpha, Function&& in_function) const
		{
			for (size_t index = 0; index < slots.size(); ++index)
			{
				const Slot& slot = slots[index];

				if (slot.state == SlotState::ALIVE && slot.model != noModel)
				{
					Transform drawn = Interpolate(slot.previous, slot.current, in_alpha);
					drawn.position.y -= slot.previousClimb + (slot.climb - slot.previousClimb) * in_alpha;

					in_function(MakeEntity(static_cast<uint32_t>(index), slot.generation), drawn, slot.model);
				}
			}
		}

	private:
		static Entity MakeEntity(uint32_t in_index, uint32_t in_generation)
		{
			return Entity{ (static_cast<uint64_t>(in_generation) << 32) | in_index };
		}

		enum class SlotState : uint8_t
		{
			FREE,

			// Spawned this tick. Usable through its handle, but not drawn or visited until the tick ends
			SPAWNING,

			ALIVE,
		};

		struct Slot
		{
			// Starts at one so no live entity is ever all zeros, which is the invalid handle
			uint32_t generation = 1;
			SlotState state = SlotState::FREE;
			bool isDestroying = false;
			OwnerId owner = engineOwner;
			ModelId model = noModel;
			Transform current;
			Transform previous;
			CharacterState character;

			// The last tick that anything in its EntityState changed in
			uint64_t changedTick = 0;
			uint32_t teleports = 0;
			double climbed = 0.0;

			// How far below that it is drawn, in metres, now and a tick ago
			double climb = 0.0;
			double previousClimb = 0.0;
		};

		struct Owner
		{
			std::string name;
			int spawnedThisTick = 0;
			bool hasBeenWarned = false;
		};

		Slot* Find(Entity in_entity);
		const Slot* Find(Entity in_entity) const;

		std::vector<Slot> slots;
		std::vector<uint32_t> freeSlots;
		std::vector<uint32_t> pendingSpawns;
		std::vector<uint32_t> pendingDestroys;
		std::vector<Owner> owners;

		struct Destroyed
		{
			uint64_t tick = 0;
			Entity entity;
		};

		// In the order they went
		std::vector<Destroyed> destroyed;

		// The one under way, or the next one between ticks. From one, so that every change is after tick zero
		uint64_t tick = 1;

		// Index zero is noModel's empty name
		std::vector<std::string> modelNames;

		// The tick each was first used in
		std::vector<uint64_t> modelTicks;
		std::unordered_map<std::string, ModelId> modelIds;
	};
}
