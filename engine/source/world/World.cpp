#include "solar/world/World.hpp"

#include "solar/core/Assert.hpp"
#include "world/EntityStore.hpp"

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
			store.SetModel(in_entity, store.FindOrAddModel(in_name));
		}
	}
}
