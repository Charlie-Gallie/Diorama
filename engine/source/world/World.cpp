#include "solar/world/World.hpp"

#include "solar/core/Assert.hpp"
#include "world/CharacterMotor.hpp"
#include "world/EntityStore.hpp"
#include "world/Terrain.hpp"

namespace solar::world
{
	namespace
	{
		// One world for now. Once a server and a client share a process, each side's code runs with its
		// own side's store set here, which is how a module acts on its own world without naming it
		EntityStore* currentStore = nullptr;
		OwnerId currentOwner = engineOwner;

		EntityStore& Store()
		{
			SOLAR_ASSERT(currentStore != nullptr, "An entity function was called with no world set");
			return *currentStore;
		}
	}

	void SetCurrentStore(EntityStore* in_store)
	{
		currentStore = in_store;
	}

	void SetCurrentOwner(OwnerId in_owner)
	{
		currentOwner = in_owner;
	}

	OwnerId GetCurrentOwner()
	{
		return currentOwner;
	}

	Entity Spawn()
	{
		return Store().Spawn(currentOwner);
	}

	void Destroy(Entity in_entity)
	{
		Store().Destroy(in_entity);
	}

	bool IsAlive(Entity in_entity)
	{
		return Store().IsAlive(in_entity);
	}

	void SetTransform(Entity in_entity, const Transform& in_transform)
	{
		Store().SetTransform(in_entity, in_transform);
	}

	Transform GetTransform(Entity in_entity)
	{
		return Store().GetTransform(in_entity);
	}

	void Teleport(Entity in_entity, const Transform& in_transform)
	{
		Store().Teleport(in_entity, in_transform);
	}

	void SetModel(Entity in_entity, std::string_view in_name)
	{
		EntityStore& store = Store();

		// Checked first, so a stale handle does not add a name to the table
		if (store.IsAlive(in_entity))
		{
			store.SetModel(in_entity, in_name.empty() ? noModel : store.FindOrAddModel(in_name));
		}
	}

	CharacterState MoveCharacter(Entity in_entity, const CharacterMove& in_move, const CharacterSettings& in_settings)
	{
		EntityStore& store = Store();

		if (store.IsAlive(in_entity) == false)
		{
			return {};
		}

		Transform transform = store.GetTransform(in_entity);
		CharacterState state = store.GetCharacterState(in_entity);

		const double climbed = StepCharacter(CurrentTerrain(), in_settings, in_move, tickSeconds, transform.position, state);

		store.SetTransform(in_entity, transform);
		store.AddClimb(in_entity, climbed);
		store.SetCharacterState(in_entity, state);

		return state;
	}

	GroundHit FindGround(double in_x, double in_z, double in_fromY, double in_toY)
	{
		GroundHit hit;
		hit.found = FindGround(CurrentTerrain(), in_x, in_z, in_fromY, in_toY, hit.height);

		return hit;
	}
}
