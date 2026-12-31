#include "cutaway/BlockFader.hpp"

#include "world/ColumnValues.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace solar::cutaway
{
	namespace
	{
		using namespace world;

		constexpr int width = RoomMap::width;
		constexpr int height = RoomMap::height;
		constexpr size_t columnCount = RoomMap::columnCount;

		static_assert(width == BlockFades::width && height == BlockFades::height, "The rooms and the fades share their blocks");

		// Seconds a block takes to go, how long after the first of what is over a building the last of that starts to, and
		// the same for its walls, which come after that
		constexpr float blockTime = 0.1f;
		constexpr float overTime = 0.06f;
		constexpr float wallTime = 0.12f;

		// Seconds everything has to have been still before the distances rays go by are worked out again
		constexpr float restBeforeClear = 0.25f;

		// Blocks between two heights that the map has moved up by
		uint64_t MoveBits(uint64_t in_bits, int in_up)
		{
			if (std::abs(in_up) >= height)
			{
				return 0;
			}

			return in_up >= 0 ? in_bits >> in_up : in_bits << -in_up;
		}

		uint8_t MoveHeight(uint8_t in_height, int in_up)
		{
			return static_cast<uint8_t>(std::clamp(in_height - in_up, 0, height));
		}
	}

	void BlockFader::Reset()
	{
		// Never the same number twice, or whoever draws it could take what comes next for what it has
		const uint64_t revision = fades.revision;

		*this = {};
		fades.revision = revision;
	}

	void BlockFader::MoveTo(const glm::i64vec3& in_minBlock)
	{
		const IVec3 moved(in_minBlock - fades.minBlock);

		fades.minBlock = in_minBlock;

		if (targets.empty())
		{
			targets.resize(columnCount);
			isMoving.resize(columnCount);
			fades.values.assign(columnCount * height, BlockFades::whole);
			return;
		}

		if (moved == IVec3(0) || hasFades == false)
		{
			return;
		}

		std::vector<Column> newTargets(columnCount);

		// Taken out of the way first, as where they go overlaps where they were
		const IVec2 low = fades.low;
		const IVec2 high = fades.high;
		const size_t acrossBytes = static_cast<size_t>(high.x - low.x) * height;
		std::vector<uint8_t> oldValues(acrossBytes * static_cast<size_t>(high.y - low.y));

		for (int z = low.y; z < high.y; ++z)
		{
			const auto row = fades.values.begin() + static_cast<std::ptrdiff_t>(BlockFades::RowOf(low.x, z));

			std::copy_n(row, acrossBytes, oldValues.begin() + static_cast<std::ptrdiff_t>(acrossBytes * static_cast<size_t>(z - low.y)));
			std::fill_n(row, acrossBytes, BlockFades::whole);
		}

		fades.low = { 0, 0 };
		fades.high = { 0, 0 };

		for (int column = 0; column < static_cast<int>(columnCount); ++column)
		{
			const int from = ColumnBeside(column, { moved.x, moved.z });

			if (from < 0 || targets[static_cast<size_t>(from)].building == 0)
			{
				continue;
			}

			Column target = targets[static_cast<size_t>(from)];
			const bool isTopGone = HasBlock(target.gone, height - 1);

			const IVec2 was = PlaceOf(from);
			const bool hasFaded = was.x >= low.x && was.x < high.x && was.y >= low.y && was.y < high.y;
			const uint8_t* const values = hasFaded ? oldValues.data() + static_cast<size_t>(was.y - low.y) * acrossBytes + static_cast<size_t>(was.x - low.x) * height : nullptr;

			// What was over the top was the same as the highest, or will be once that has stopped moving, which nothing would
			// tell the rest of them about
			const uint8_t overTop = hasFaded && values[height - 1] == BlockFades::clear ? BlockFades::clear : (isTopGone ? BlockFades::gone : BlockFades::whole);

			target.gone = MoveBits(target.gone, moved.y) | (isTopGone ? BitsFrom(height - moved.y, height) : 0);
			target.lid = MoveHeight(target.lid, moved.y);
			target.top = MoveHeight(target.top, moved.y);
			target.low = MoveHeight(target.low, moved.y);
			newTargets[static_cast<size_t>(column)] = target;

			if (hasFaded == false)
			{
				continue;
			}

			AddToBox(column);

			for (int y = 0; y < height; ++y)
			{
				const int before = y + moved.y;
				ValueOf(column, y) = before < 0 ? BlockFades::whole : (before < height ? values[before] : overTop);
			}
		}

		std::fill(isMoving.begin(), isMoving.end(), uint64_t{ 0 });

		std::erase_if(moving, [&](Moving& inout_block)
		{
			const int to = ColumnBeside(inout_block.column, { -moved.x, -moved.z });

			inout_block.column = to;
			inout_block.y -= moved.y;

			if (to < 0 || inout_block.y < 0 || inout_block.y >= height)
			{
				return true;
			}

			isMoving[static_cast<size_t>(to)] |= uint64_t{ 1 } << inout_block.y;
			return false;
		});

		targets = std::move(newTargets);
		++fades.revision;
	}

	void BlockFader::SetTargets(const RoomMap& in_rooms, std::vector<Column> in_columns, bool in_isAtOnce)
	{
		// Which buildings have something changing over their walls and which in them, as the second waits for the first
		std::vector<uint8_t> changes(1);

		fades.low = { 0, 0 };
		fades.high = { 0, 0 };

		for (size_t column = 0; column < columnCount; ++column)
		{
			const Column& target = in_columns[column];

			if ((target.gone | targets[column].gone | isMoving[column]) != 0)
			{
				AddToBox(static_cast<int>(column));
			}

			const uint64_t changed = (target.gone ^ targets[column].gone) & in_rooms.solid[column];

			changes.resize(std::max(changes.size(), static_cast<size_t>(target.building) + 1));
			changes[target.building] |= (changed & BitsFrom(target.lid, height)) != 0 ? 1 : 0;
			changes[target.building] |= (changed & BitsFrom(0, target.lid)) != 0 ? 2 : 0;
		}

		bool hasChanged = false;
		bool isAnyGone = false;

		for (int column = 0; column < static_cast<int>(columnCount); ++column)
		{
			const size_t index = static_cast<size_t>(column);
			const uint64_t before = targets[index].gone;
			Column& target = in_columns[index];

			isAnyGone = isAnyGone || target.gone != 0;

			if (target.gone == before)
			{
				targets[index] = target;
				continue;
			}

			// One that is not part of anything any more goes back as what it was
			if (target.building == 0)
			{
				target = targets[index];
				target.gone = 0;
			}

			hasChanged = true;
			targets[index] = target;

			const uint64_t solid = in_rooms.solid[index];
			const uint8_t change = target.building < changes.size() ? changes[target.building] : uint8_t{ 0 };

			for (uint64_t left = target.gone ^ before; left != 0; left &= left - 1)
			{
				const int y = LowestBit(left);
				const uint64_t bit = uint64_t{ 1 } << y;
				const bool isGoing = (target.gone & bit) != 0;
				uint8_t& value = ValueOf(column, y);

				// Rays have to stop at it from the first moment there is anything of it
				value = std::min(value, BlockFades::gone);

				if ((isMoving[index] & bit) != 0)
				{
					continue;
				}

				if ((solid & bit) == 0)
				{
					value = isGoing ? BlockFades::gone : BlockFades::whole;
					continue;
				}

				const float over = target.top > target.lid ? std::clamp((y - target.lid) / static_cast<float>(target.top - target.lid), 0.0f, 1.0f) : 0.0f;
				const float down = target.lid > target.low ? std::clamp((target.lid - 1 - y) / static_cast<float>(target.lid - target.low), 0.0f, 1.0f) : 0.0f;

				Moving block;
				block.column = column;
				block.y = y;
				block.isGoing = isGoing;
				block.amount = isGoing ? 0.0f : 1.0f;

				if (y >= target.lid)
				{
					block.wait = isGoing ? (1.0f - over) * overTime : over * overTime + ((change & 2) != 0 ? wallTime : 0.0f);
				}
				else
				{
					block.wait = isGoing ? down * wallTime + ((change & 1) != 0 ? overTime : 0.0f) : (1.0f - down) * wallTime;
				}

				moving.push_back(block);
				isMoving[index] |= bit;
			}
		}

		if (in_isAtOnce && (hasChanged || moving.empty() == false))
		{
			SettleAll();
			hasChanged = true;
		}

		if (hasChanged)
		{
			hasFades = hasFades || isAnyGone;
			isLoose = true;
			restTime = 0.0f;
			++fades.revision;
		}
	}

	void BlockFader::AddToBox(int in_column)
	{
		const IVec2 place = PlaceOf(in_column);
		const bool isFirst = fades.IsWhole();

		fades.low = isFirst ? place : glm::min(fades.low, place);
		fades.high = isFirst ? place + 1 : glm::max(fades.high, place + 1);
	}

	void BlockFader::Settle(int in_column, int in_y)
	{
		const Column& target = targets[static_cast<size_t>(in_column)];
		ValueOf(in_column, in_y) = HasBlock(target.gone, in_y) ? BlockFades::gone : BlockFades::whole;
	}

	void BlockFader::SettleAll()
	{
		for (const Moving& block : moving)
		{
			Settle(block.column, block.y);
		}

		moving.clear();
		std::fill(isMoving.begin(), isMoving.end(), uint64_t{ 0 });
	}

	void BlockFader::Update(float in_deltaTime)
	{
		if (hasFades == false)
		{
			return;
		}

		if (moving.empty() == false)
		{
			restTime = 0.0f;
			isLoose = true;
			++fades.revision;

			std::erase_if(moving, [&](Moving& inout_block)
			{
				const Column& target = targets[static_cast<size_t>(inout_block.column)];
				const bool isGoing = HasBlock(target.gone, inout_block.y);

				// Turned round on the way, from however far it had got
				if (isGoing != inout_block.isGoing)
				{
					inout_block.isGoing = isGoing;
					inout_block.wait = 0.0f;
				}

				const float moved = std::max(in_deltaTime - inout_block.wait, 0.0f) / blockTime;

				inout_block.wait = std::max(inout_block.wait - in_deltaTime, 0.0f);
				inout_block.amount = std::clamp(inout_block.amount + (isGoing ? moved : -moved), 0.0f, 1.0f);

				ValueOf(inout_block.column, inout_block.y) = static_cast<uint8_t>(std::lround(inout_block.amount * BlockFades::gone));

				if (inout_block.amount != (isGoing ? 1.0f : 0.0f))
				{
					return false;
				}

				isMoving[static_cast<size_t>(inout_block.column)] &= ~(uint64_t{ 1 } << inout_block.y);
				return true;
			});

			return;
		}

		restTime += in_deltaTime;

		if (isLoose == false || restTime < restBeforeClear)
		{
			return;
		}

		isLoose = false;
		hasFades = false;

		for (int column = 0; column < static_cast<int>(columnCount); ++column)
		{
			const Column& target = targets[static_cast<size_t>(column)];

			hasFades = hasFades || target.gone != 0;

			for (uint64_t left = target.gone & BitsFrom(target.lid, height); left != 0; left &= left - 1)
			{
				ValueOf(column, LowestBit(left)) = BlockFades::clear;
			}
		}

		++fades.revision;
	}

	uint8_t BlockFader::GetFade(const glm::i64vec3& in_block) const
	{
		glm::i64vec3 place = in_block - fades.minBlock;
		place.y = std::min<int64_t>(place.y, height - 1);

		if (hasFades == false || RoomMap::IsInside(place) == false)
		{
			return BlockFades::whole;
		}

		const int column = RoomMap::ColumnIndex(static_cast<int>(place.x), static_cast<int>(place.z));

		return fades.values[static_cast<size_t>(RoomMap::BlockIndex(column, static_cast<int>(place.y)))];
	}
}
