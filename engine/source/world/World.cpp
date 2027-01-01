#include "solar/world/World.hpp"

#include "solar/core/Assert.hpp"
#include "solar/core/Log.hpp"
#include "world/CallContext.hpp"
#include "world/CharacterMotor.hpp"
#include "world/WorldState.hpp"

#include <algorithm>
#include <vector>

namespace solar::world
{
namespace
{
WorldState& World()
{
	const CallContext& context = GetCallContext();
	SOLAR_ASSERT(context.generator == nullptr, "A module that makes terrain can do nothing else to the world");

	return *context.world;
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
	const BlockType type = GetCallContext().world->terrain.GetBlockTypes().Find(in_name);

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

	const CallContext& context = GetCallContext();
	GeneratorCall* const generator = context.generator;

	if (generator != nullptr && generator->wanted != in_coord)
	{
		if (generator->build.hasSetOtherChunk.exchange(true) == false)
		{
			SOLAR_LOG_WARN(WORLD, "{} set chunk {} {} {}, which is not the one it was asked for. That and any others like it are ignored. This is only said once", generator->build.name, in_coord.x, in_coord.y, in_coord.z);
		}

		return;
	}

	const BlockTypes& blockTypes = context.world->terrain.GetBlockTypes();

	// Most blocks are the same as the one before, so only looking when they are not is several times faster
	const auto isBad = [&blockTypes, lastGood = MakeBlock(airBlock)](BlockEntry in_entry) mutable
	{
		if (in_entry == lastGood)
		{
			return false;
		}

		const bool isGood = blockTypes.Has(in_entry);
		lastGood = isGood ? in_entry : lastGood;

		return isGood == false;
	};

	const auto set = [&](std::span<const BlockEntry> in_goodBlocks)
	{
		if (generator != nullptr)
		{
			std::copy(in_goodBlocks.begin(), in_goodBlocks.end(), generator->blocks.begin());
		}
		else
		{
			World().terrain.SetChunk(in_coord, in_goodBlocks);
		}
	};

	const auto firstBad = std::find_if(in_blocks.begin(), in_blocks.end(), isBad);

	if (firstBad == in_blocks.end())
	{
		set(in_blocks);
		return;
	}

	// Only those become air, as somebody could fall through a whole chunk that was missing
	if (generator != nullptr ? generator->build.hasSetBadBlocks.exchange(true) == false : World().settersOfBadBlocks.insert(context.owner).second)
	{
		SOLAR_LOG_WARN(
			WORLD,
			"{} set block {} of chunk {} {} {} to 0x{:x}, which is not a block. It and any others like it are air. This is only said once",
			generator != nullptr ? generator->build.name : World().entities.GetOwnerName(context.owner), firstBad - in_blocks.begin(), in_coord.x, in_coord.y, in_coord.z, firstBad->value
		);
	}

	std::vector<BlockEntry> blocks(in_blocks.begin(), in_blocks.end());
	std::replace_if(blocks.begin(), blocks.end(), isBad, MakeBlock(airBlock));
	set(blocks);
}

BlockEntry GetBlock(const BlockPosition& in_position)
{
	return World().terrain.GetBlock(in_position.x, in_position.y, in_position.z);
}

bool SetBlock(const BlockPosition& in_position, BlockEntry in_block)
{
	WorldState& world = World();

	if (world.terrain.GetBlockTypes().Has(in_block) == false)
	{
		const OwnerId owner = GetCallContext().owner;

		if (world.settersOfBadBlocks.insert(owner).second)
		{
			SOLAR_LOG_WARN(
				WORLD,
				"{} set a block to 0x{:x}, which is not a block. Any like it are ignored. This is only said once",
				world.entities.GetOwnerName(owner), in_block.value
			);
		}

		return false;
	}

	if (world.terrain.HasChunk(ChunkOf(in_position.x, in_position.y, in_position.z)) == false)
	{
		return false;
	}

	world.terrain.SetBlock(in_position.x, in_position.y, in_position.z, in_block);

	return true;
}

uint64_t GetSeed()
{
	return GetCallContext().world->seed;
}
}
