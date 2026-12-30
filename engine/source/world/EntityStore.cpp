#include "world/EntityStore.hpp"

#include "solar/core/Log.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace solar::world
{
	namespace
	{
		// How many entities one module may spawn in one tick. High enough that nothing reasonable meets
		// it, low enough that a module spawning from its own spawn handler stops rather than taking the
		// server down with it. Becomes a server setting once there are settings
		constexpr int spawnBudgetPerTick = 10000;

		// How much of the way a climb is still drawn behind is left each tick, and when it is as good as caught up, in metres.
		// A block takes a few ticks, as any longer sinks them into a flight of stairs
		constexpr double climbLeft = 0.55;
		constexpr double leastClimb = 0.002;

		constexpr uint32_t maxGeneration = std::numeric_limits<uint32_t>::max();

		uint32_t IndexOf(Entity in_entity)
		{
			return static_cast<uint32_t>(in_entity.value);
		}

		uint32_t GenerationOf(Entity in_entity)
		{
			return static_cast<uint32_t>(in_entity.value >> 32);
		}

		// NaN or infinity anywhere in a transform would reach the renderer, which sorts by distance, and
		// a sort given NaN is undefined behaviour rather than merely wrong
		bool IsFinite(const Transform& in_transform)
		{
			const DVec3& p = in_transform.position;
			const Quat& r = in_transform.rotation;

			return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
				std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.z) && std::isfinite(r.w) &&
				std::isfinite(in_transform.scale);
		}
	}

	EntityStore::EntityStore()
	{
		owners.push_back({ .name = "the engine" });
		modelNames.emplace_back();
	}

	OwnerId EntityStore::AddOwner(std::string_view in_name)
	{
		owners.push_back({ .name = std::string(in_name) });
		return static_cast<OwnerId>(owners.size() - 1);
	}

	Entity EntityStore::Spawn(OwnerId in_owner)
	{
		Owner& owner = owners[in_owner];

		// The engine's own spawning, such as a chunk's generated entities, is not limited
		if (in_owner != engineOwner && owner.spawnedThisTick >= spawnBudgetPerTick)
		{
			if (owner.hasBeenWarned == false)
			{
				SOLAR_LOG_WARN(WORLD, "{} tried to spawn more than {} entities in one tick, so the rest were refused. This is only said once", owner.name, spawnBudgetPerTick);
				owner.hasBeenWarned = true;
			}

			return {};
		}

		++owner.spawnedThisTick;

		uint32_t index = 0;

		if (freeSlots.empty())
		{
			index = static_cast<uint32_t>(slots.size());
			slots.emplace_back();
		}
		else
		{
			index = freeSlots.back();
			freeSlots.pop_back();
		}

		Slot& slot = slots[index];
		slot.state = SlotState::SPAWNING;
		slot.isDestroying = false;
		slot.owner = in_owner;
		slot.model = noModel;
		slot.current = {};
		slot.previous = {};
		slot.character = {};
		slot.climb = 0.0;
		slot.previousClimb = 0.0;

		pendingSpawns.push_back(index);

		return MakeEntity(index, slot.generation);
	}

	void EntityStore::Destroy(Entity in_entity)
	{
		Slot* slot = Find(in_entity);

		if (slot != nullptr && slot->isDestroying == false)
		{
			slot->isDestroying = true;
			pendingDestroys.push_back(IndexOf(in_entity));
		}
	}

	bool EntityStore::IsAlive(Entity in_entity) const
	{
		return Find(in_entity) != nullptr;
	}

	void EntityStore::DestroyOwnedBy(OwnerId in_owner)
	{
		for (uint32_t index = 0; index < slots.size(); ++index)
		{
			Slot& slot = slots[index];

			if (slot.state != SlotState::FREE && slot.owner == in_owner && slot.isDestroying == false)
			{
				slot.isDestroying = true;
				pendingDestroys.push_back(index);
			}
		}
	}

	void EntityStore::SetTransform(Entity in_entity, const Transform& in_transform)
	{
		Slot* slot = Find(in_entity);

		if (slot == nullptr || IsFinite(in_transform) == false)
		{
			return;
		}

		slot->current = in_transform;

		// Something placed in the tick it was spawned appears there rather than sliding in from the origin
		if (slot->state == SlotState::SPAWNING)
		{
			slot->previous = in_transform;
		}
	}

	Transform EntityStore::GetTransform(Entity in_entity) const
	{
		const Slot* slot = Find(in_entity);
		return slot != nullptr ? slot->current : Transform{};
	}

	void EntityStore::Teleport(Entity in_entity, const Transform& in_transform)
	{
		Slot* slot = Find(in_entity);

		if (slot != nullptr && IsFinite(in_transform))
		{
			slot->current = in_transform;
			slot->previous = in_transform;
			slot->character = {};
			slot->climb = 0.0;
			slot->previousClimb = 0.0;
		}
	}

	CharacterState EntityStore::GetCharacterState(Entity in_entity) const
	{
		const Slot* slot = Find(in_entity);

		return slot != nullptr ? slot->character : CharacterState{};
	}

	void EntityStore::SetCharacterState(Entity in_entity, const CharacterState& in_state)
	{
		if (Slot* slot = Find(in_entity))
		{
			slot->character = in_state;
		}
	}

	bool EntityStore::GetDrawnTransform(Entity in_entity, float in_alpha, Transform& out_transform) const
	{
		const Slot* slot = Find(in_entity);

		if (slot == nullptr)
		{
			return false;
		}

		out_transform = Interpolate(slot->previous, slot->current, in_alpha);

		return true;
	}

	void EntityStore::AddClimb(Entity in_entity, double in_height)
	{
		if (Slot* slot = Find(in_entity))
		{
			slot->climb += in_height;
		}
	}

	int EntityStore::GetAliveCount() const
	{
		return static_cast<int>(std::count_if(slots.begin(), slots.end(), [](const Slot& in_slot)
		{
			return in_slot.state != SlotState::FREE;
		}));
	}

	void EntityStore::SetModel(Entity in_entity, ModelId in_model)
	{
		Slot* slot = Find(in_entity);

		if (slot != nullptr)
		{
			slot->model = in_model;
		}
	}

	ModelId EntityStore::FindOrAddModel(std::string_view in_name)
	{
		// Copied, since a name a module passes lives in the module's memory and only for the call
		std::string name(in_name);

		const auto found = modelIds.find(name);

		if (found != modelIds.end())
		{
			return found->second;
		}

		const ModelId model = static_cast<ModelId>(modelNames.size());
		modelNames.push_back(name);
		modelIds.emplace(std::move(name), model);

		return model;
	}

	std::string_view EntityStore::GetModelName(ModelId in_model) const
	{
		return in_model < modelNames.size() ? std::string_view(modelNames[in_model]) : std::string_view();
	}

	void EntityStore::BeginTick()
	{
		for (Slot& slot : slots)
		{
			if (slot.state != SlotState::FREE)
			{
				slot.previous = slot.current;
				slot.previousClimb = slot.climb;
				slot.climb = std::fabs(slot.climb) > leastClimb ? slot.climb * climbLeft : 0.0;
			}
		}
	}

	void EntityStore::EndTick()
	{
		for (uint32_t index : pendingDestroys)
		{
			Slot& slot = slots[index];
			slot.state = SlotState::FREE;
			slot.isDestroying = false;
			slot.model = noModel;

			// Every handle to the old entity stops matching. A slot that has used up every generation is
			// retired rather than wrapped, so no handle can ever reach the wrong entity, at the cost of one
			// slot each time it happens
			if (slot.generation < maxGeneration)
			{
				++slot.generation;
				freeSlots.push_back(index);
			}
		}

		// One destroyed in the same tick it was spawned is already free, and stays that way
		for (uint32_t index : pendingSpawns)
		{
			Slot& slot = slots[index];

			if (slot.state == SlotState::SPAWNING)
			{
				slot.state = SlotState::ALIVE;
			}
		}

		pendingDestroys.clear();
		pendingSpawns.clear();

		for (Owner& owner : owners)
		{
			owner.spawnedThisTick = 0;
		}
	}

	Transform EntityStore::Interpolate(const Transform& in_from, const Transform& in_to, float in_alpha)
	{
		return {
			.position = Lerp(in_from.position, in_to.position, in_alpha),
			.rotation = Nlerp(in_from.rotation, in_to.rotation, in_alpha),
			.scale = in_from.scale + (in_to.scale - in_from.scale) * in_alpha,
		};
	}

	EntityStore::Slot* EntityStore::Find(Entity in_entity)
	{
		return const_cast<Slot*>(static_cast<const EntityStore*>(this)->Find(in_entity));
	}

	const EntityStore::Slot* EntityStore::Find(Entity in_entity) const
	{
		const uint32_t index = IndexOf(in_entity);

		if (index >= slots.size())
		{
			return nullptr;
		}

		const Slot& slot = slots[index];

		if (slot.state == SlotState::FREE || slot.generation != GenerationOf(in_entity))
		{
			return nullptr;
		}

		return &slot;
	}
}
