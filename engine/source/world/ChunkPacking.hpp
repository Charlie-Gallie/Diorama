#pragma once

#include "solar/world/Block.hpp"

#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace solar::world
{
class BlockTypes;

// Makes a chunk small enough to send: a list of the different blocks in it, then runs of blocks that are either all the
// same or each the same as the one under it. Between them those cover open ground and what is below it, so it comes
// to about a hundredth of the size.
//
// in_blocks has to hold chunkBlockCount entries. Replaces what is in out_packed. Which way air is turned means
// nothing and is not kept
void PackChunk(std::span<const BlockEntry> in_blocks, std::vector<uint8_t>& out_packed);

// Puts it back into out_blocks, which has to have room for chunkBlockCount. False if it is not exactly one chunk
// of blocks that exist, which leaves some of out_blocks written
[[nodiscard]] bool UnpackChunk(std::span<const uint8_t> in_packed, const BlockTypes& in_blockTypes, std::span<BlockEntry> out_blocks);

// Copies a packed chunk with other numbers for its types, as a save has numbers of its own.
// in_renumber is asked once about each type, and returns false for one that does not exist.
// Whether the rest is a whole chunk is not checked. False if its list of blocks is not one.
[[nodiscard]] bool RenumberChunk(
	std::span<const uint8_t> in_packed,
	const std::function<bool(BlockType in_type, BlockType& out_type)>& in_renumber,
	std::vector<uint8_t>& out_packed
);
}
