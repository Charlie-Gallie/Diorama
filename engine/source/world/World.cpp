#include "solar/world/World.hpp"

#include "solar/core/Log.hpp"
#include "world/CallContext.hpp"
#include "world/CharacterMotor.hpp"
#include "world/WorldState.hpp"

namespace solar::world
{
	namespace
	{
		WorldState& World()
		{
			return *GetCallContext().world;
		}
	}

	Entity Spawn()
	{
		return World().entities.Spawn(GetCallContext().owner);
	}

	void Destroy(Entity in_entity)
	{
		World().entities.Destroy(in_entity);
	}

	bool IsAlive(Entity in_entity)
	{
		return World().entities.IsAlive(in_entity);
	}

	void SetTransform(Entity in_entity, const Transform& in_transform)
	{
		World().entities.SetTransform(in_entity, in_transform);
	}

	Transform GetTransform(Entity in_entity)
	{
		return World().entities.GetTransform(in_entity);
	}

	void Teleport(Entity in_entity, const Transform& in_transform)
	{
		World().entities.Teleport(in_entity, in_transform);
	}

	void SetModel(Entity in_entity, std::string_view in_name)
	{
		EntityStore& store = World().entities;

		// Checked first, so a stale handle does not add a name to the table
		if (store.IsAlive(in_entity))
		{
			store.SetModel(in_entity, in_name.empty() ? noModel : store.FindOrAddModel(in_name));
		}
	}

	CharacterState MoveCharacter(Entity in_entity, const CharacterMove& in_move, const CharacterSettings& in_settings)
	{
		EntityStore& store = World().entities;

		if (store.IsAlive(in_entity) == false)
		{
			return {};
		}

		Transform transform = store.GetTransform(in_entity);
		CharacterState state = store.GetCharacterState(in_entity);

		const double climbed = StepCharacter(World().terrain, in_settings, in_move, tickSeconds, transform.position, state);

		store.SetTransform(in_entity, transform);
		store.AddClimb(in_entity, climbed);
		store.SetCharacterState(in_entity, state);

		return state;
	}

	GroundHit FindGround(double in_x, double in_z, double in_fromY, double in_toY)
	{
		GroundHit hit;
		hit.found = FindGround(World().terrain, in_x, in_z, in_fromY, in_toY, hit.height);

		return hit;
	}

	BlockType FindBlockType(std::string_view in_name)
	{
		const BlockType type = World().terrain.GetBlockTypes().Find(in_name);

		if (type == airBlock && in_name != "air")
		{
			SOLAR_LOG_WARN(WORLD, "No block type is called {}, so it will be air", in_name);
		}

		return type;
	}

	void SetChunk(const ChunkCoord& in_coord, std::span<const BlockEntry> in_blocks)
	{
		// Checked here rather than asserted, because a module can pass any count
		if (in_blocks.size() != chunkBlockCount)
		{
			SOLAR_LOG_WARN(WORLD, "Ignoring chunk {} {} {}, which was given {} blocks rather than {}", in_coord.x, in_coord.y, in_coord.z, in_blocks.size(), chunkBlockCount);
			return;
		}

		World().terrain.SetChunk(in_coord, in_blocks);
	}

	uint64_t GetSeed()
	{
		return World().seed;
	}
}
