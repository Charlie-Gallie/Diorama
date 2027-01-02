#include "world/ChunkPacking.hpp"

#include "solar/core/Assert.hpp"
#include "world/BlockTypes.hpp"

#include <algorithm>
#include <cstddef>
#include <unordered_map>

namespace solar::world
{
namespace
{
// What a run says instead of which kind it is, for blocks that are each the same as the one under it. Kinds
// count from after it
constexpr uint32_t sameAsBelow = 0;
constexpr uint32_t firstKind = 1;

// How much further on the block above is
constexpr size_t layer = static_cast<size_t>(ChunkBlockIndex(0, 1, 0));

bool IsAboveAnother(size_t in_index)
{
	return in_index / layer % chunkBlocks > 0;
}

// Seven bits to a byte, lowest first, with the top bit set on all but the last. Small numbers are by far the
// most common, and take one
void WriteNumber(uint32_t in_value, std::vector<uint8_t>& inout_bytes)
{
	while (in_value >= 0x80)
	{
		inout_bytes.push_back(static_cast<uint8_t>(in_value | 0x80));
		in_value >>= 7;
	}

	inout_bytes.push_back(static_cast<uint8_t>(in_value));
}

bool ReadNumber(std::span<const uint8_t>& inout_bytes, uint32_t& out_value)
{
	out_value = 0;

	// Five bytes are enough for 32 bits
	for (uint32_t shift = 0; shift < 35 && inout_bytes.empty() == false; shift += 7)
	{
		const uint8_t byte = inout_bytes.front();
		inout_bytes = inout_bytes.subspan(1);
		out_value |= static_cast<uint32_t>(byte & 0x7F) << shift;

		if (byte < 0x80)
		{
			return true;
		}
	}

	return false;
}
}

void PackChunk(std::span<const BlockEntry> in_blocks, std::vector<uint8_t>& out_packed)
{
	SOLAR_ASSERT(in_blocks.size() == chunkBlockCount, "A chunk is {} blocks, not {}", chunkBlockCount, in_blocks.size());

	const auto valueAt = [&](size_t in_index)
	{
		return BlockTypeOf(in_blocks[in_index]) == airBlock ? 0u : in_blocks[in_index].value;
	};

	std::vector<uint32_t> kinds;
	std::unordered_map<uint32_t, uint32_t> places;
	std::vector<uint8_t> runs;

	for (size_t start = 0; start < in_blocks.size();)
	{
		const uint32_t value = valueAt(start);
		size_t end = start + 1;

		while (end < in_blocks.size() && valueAt(end) == value)
		{
			++end;
		}

		size_t endBelow = start;

		while (endBelow < in_blocks.size() && IsAboveAnother(endBelow) && valueAt(endBelow) == valueAt(endBelow - layer))
		{
			++endBelow;
		}

		if (endBelow >= end)
		{
			WriteNumber(sameAsBelow, runs);
			WriteNumber(static_cast<uint32_t>(endBelow - start - 1), runs);
			start = endBelow;
			continue;
		}

		const auto [place, isNew] = places.try_emplace(value, static_cast<uint32_t>(kinds.size()));

		if (isNew)
		{
			kinds.push_back(value);
		}

		WriteNumber(place->second + firstKind, runs);
		WriteNumber(static_cast<uint32_t>(end - start - 1), runs);
		start = end;
	}

	out_packed.clear();
	WriteNumber(static_cast<uint32_t>(kinds.size()), out_packed);

	for (const uint32_t kind : kinds)
	{
		WriteNumber(kind, out_packed);
	}

	out_packed.insert(out_packed.end(), runs.begin(), runs.end());
}

bool UnpackChunk(std::span<const uint8_t> in_packed, const BlockTypes& in_blockTypes, std::span<BlockEntry> out_blocks)
{
	SOLAR_ASSERT(out_blocks.size() == chunkBlockCount, "A chunk is {} blocks, not {}", chunkBlockCount, out_blocks.size());

	uint32_t kindCount = 0;

	if (ReadNumber(in_packed, kindCount) == false || kindCount > chunkBlockCount)
	{
		return false;
	}

	std::vector<BlockEntry> kinds(kindCount);

	for (BlockEntry& kind : kinds)
	{
		if (ReadNumber(in_packed, kind.value) == false || in_blockTypes.Has(kind) == false)
		{
			return false;
		}
	}

	size_t filled = 0;

	while (filled < out_blocks.size())
	{
		uint32_t kind = 0;
		uint32_t more = 0;

		if (ReadNumber(in_packed, kind) == false || ReadNumber(in_packed, more) == false || kind >= kindCount + firstKind || more >= out_blocks.size() - filled)
		{
			return false;
		}

		const size_t end = filled + static_cast<size_t>(more) + 1;

		for (; filled < end; ++filled)
		{
			if (kind != sameAsBelow)
			{
				out_blocks[filled] = kinds[kind - firstKind];
			}
			else if (IsAboveAnother(filled))
			{
				out_blocks[filled] = out_blocks[filled - layer];
			}
			else
			{
				return false;
			}
		}
	}

	return in_packed.empty();
}

bool RenumberChunk(
	std::span<const uint8_t> in_packed,
	const std::function<bool(BlockType in_type, BlockType& out_type)>& in_renumber,
	std::vector<uint8_t>& out_packed
)
{
	uint32_t kindCount = 0;

	if (ReadNumber(in_packed, kindCount) == false || kindCount > chunkBlockCount)
	{
		return false;
	}

	out_packed.clear();
	WriteNumber(kindCount, out_packed);

	for (uint32_t index = 0; index < kindCount; ++index)
	{
		BlockEntry kind;
		BlockType type;

		if (ReadNumber(in_packed, kind.value) == false || in_renumber(BlockTypeOf(kind), type) == false)
		{
			return false;
		}

		WriteNumber(MakeBlock(type, BlockOrientationOf(kind)).value, out_packed);
	}

	out_packed.insert(out_packed.end(), in_packed.begin(), in_packed.end());

	return true;
}
}
