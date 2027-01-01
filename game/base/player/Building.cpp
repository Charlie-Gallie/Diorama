#include "Building.hpp"

#include <cmath>
#include <cstdint>

#include "solar/player/Player.hpp"
#include "solar/world/Block.hpp"

using namespace solar;

namespace building
{
namespace
{
constexpr double BLOCK_METERS = static_cast<double>(world::blockVoxels) / world::voxelsPerMetre;

// How far from the middle of the character a block can be broken or placed.
constexpr double REACH_METERS = 6.0;

// The outline model is one voxel bigger than a block on every side, so it is outside the faces.
constexpr double OUTLINE_OVERHANG_METERS = 0.025;

// Standing against a block is not being inside it, whatever the rounding.
constexpr double TOUCHING_METERS = 0.001;

// Lost when the module is rebuilt, and spawned again in Initialize.
world::Entity outline;

DVec3 GetCorner(const world::BlockPosition& in_block)
{
	return {
		static_cast<double>(in_block.x) * BLOCK_METERS,
		static_cast<double>(in_block.y) * BLOCK_METERS,
		static_cast<double>(in_block.z) * BLOCK_METERS,
	};
}

bool IsInReach(const world::BlockPosition& in_block, const DVec3& in_feet, const world::CharacterSettings& in_settings)
{
	const DVec3 corner = GetCorner(in_block);
	const double x = corner.x + BLOCK_METERS * 0.5 - in_feet.x;
	const double y = corner.y + BLOCK_METERS * 0.5 - (in_feet.y + in_settings.height * 0.5);
	const double z = corner.z + BLOCK_METERS * 0.5 - in_feet.z;

	return x * x + y * y + z * z <= REACH_METERS * REACH_METERS;
}

bool IsInsideCharacter(
	const world::BlockPosition& in_block,
	const DVec3& in_feet,
	const world::CharacterSettings& in_settings
)
{
	const auto overlaps = [](double in_low, double in_high, double in_blockLow)
	{
		return in_blockLow < in_high - TOUCHING_METERS && in_blockLow + BLOCK_METERS > in_low + TOUCHING_METERS;
	};

	const DVec3 corner = GetCorner(in_block);
	const double halfWidth = in_settings.halfWidth;

	return overlaps(in_feet.x - halfWidth, in_feet.x + halfWidth, corner.x) &&
		overlaps(in_feet.y, in_feet.y + in_settings.height, corner.y) &&
		overlaps(in_feet.z - halfWidth, in_feet.z + halfWidth, corner.z);
}

bool IsAir(const world::BlockPosition& in_block)
{
	return world::BlockTypeOf(world::GetBlock(in_block)) == world::airBlock;
}

void Apply(const player::Action& in_action, const DVec3& in_feet, const world::CharacterSettings& in_settings)
{
	// The block may have gone since the player clicked on it.
	if (in_action.isOnBlock == false || IsAir(in_action.block))
	{
		return;
	}

	if (in_action.kind == player::ActionKind::PICK)
	{
		player::SetHeldBlock(world::GetBlock(in_action.block));
		return;
	}

	if (IsInReach(in_action.block, in_feet, in_settings) == false)
	{
		return;
	}

	if (in_action.kind == player::ActionKind::PRIMARY)
	{
		world::SetBlock(in_action.block, world::MakeBlock(world::airBlock));
		return;
	}

	const world::BlockEntry held = player::GetHeldBlock();
	const bool isFree = IsAir(in_action.beside) && IsInsideCharacter(in_action.beside, in_feet, in_settings) == false;

	if (in_action.kind == player::ActionKind::SECONDARY && world::BlockTypeOf(held) != world::airBlock && isFree)
	{
		world::SetBlock(in_action.beside, held);
	}
}

void UpdateOutline(const DVec3& in_feet, const world::CharacterSettings& in_settings)
{
	const player::Input input = player::GetInput();

	// A point on a face belongs to the blocks on both sides of it, so this steps back into the one that was hit.
	const DVec3 inside = input.cursorPoint - input.cursorNormal * 0.01;
	const world::BlockPosition block = {
		static_cast<int64_t>(std::floor(inside.x / BLOCK_METERS)),
		static_cast<int64_t>(std::floor(inside.y / BLOCK_METERS)),
		static_cast<int64_t>(std::floor(inside.z / BLOCK_METERS)),
	};

	// The block may have been broken this very tick.
	if (input.cursorOnBlock == false || IsInReach(block, in_feet, in_settings) == false || IsAir(block))
	{
		world::SetModel(outline, "");
		return;
	}

	const DVec3 corner = GetCorner(block);
	world::Transform transform;
	transform.position = {
		corner.x + BLOCK_METERS * 0.5,
		corner.y - OUTLINE_OVERHANG_METERS,
		corner.z + BLOCK_METERS * 0.5,
	};

	world::SetModel(outline, "base:block_outline");
	world::Teleport(outline, transform);
}
}

void Initialize()
{
	outline = world::Spawn();

	// Something to build with from the start.
	if (world::BlockTypeOf(player::GetHeldBlock()) == world::airBlock)
	{
		player::SetHeldBlock(world::MakeBlock(world::FindBlockType("base:planks")));
	}
}

void Update(world::Entity in_character, const world::CharacterSettings& in_settings)
{
	const DVec3 feet = world::GetTransform(in_character).position;
	const int32_t count = player::GetActionCount();

	for (int32_t index = 0; index < count; ++index)
	{
		Apply(player::GetAction(index), feet, in_settings);
	}

	UpdateOutline(feet, in_settings);
}
}
