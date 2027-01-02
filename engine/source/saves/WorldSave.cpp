#include "saves/WorldSave.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <span>
#include <system_error>
#include <utility>

#include "net/Encoding.hpp"
#include "packages/TomlFile.hpp"
#include "solar/core/Filesystem.hpp"
#include "solar/core/Log.hpp"
#include "solar/world/World.hpp"
#include "world/BlockTypes.hpp"
#include "world/ChunkPacking.hpp"
#include "world/WorldState.hpp"

namespace solar
{
namespace
{
// Raised whenever a world that is saved could not be read by an older game.
constexpr int64_t FORMAT = 1;

// How many chunks a file has along each side.
constexpr int64_t FILE_CHUNKS = 8;

constexpr double SECONDS_BETWEEN_SAVES = 10.0;
constexpr auto TICKS_BETWEEN_SAVES = static_cast<uint64_t>(SECONDS_BETWEEN_SAVES / world::tickSeconds);

constexpr std::string_view CHUNKS_EXTENSION = ".chunks";

struct SavedChunk
{
	world::ChunkCoord coord;

	// As PackChunk makes it, but with places in SavedChunks::names as the types.
	std::vector<uint8_t> packed;
};

// What is in a file, which is written as a message is.
struct SavedChunks
{
	std::vector<std::string> names;
	std::vector<SavedChunk> chunks;
};

world::ChunkCoord FileOf(const world::ChunkCoord& in_chunk)
{
	const auto divide = [](int64_t in_value)
	{
		return (in_value - ((in_value % FILE_CHUNKS) + FILE_CHUNKS) % FILE_CHUNKS) / FILE_CHUNKS;
	};

	return { divide(in_chunk.x), divide(in_chunk.y), divide(in_chunk.z) };
}

std::string NameOf(const world::ChunkCoord& in_file)
{
	return std::to_string(in_file.x) + "." + std::to_string(in_file.y) + "." + std::to_string(in_file.z);
}

bool IsThere(const std::string& in_path)
{
	int64_t time = 0;

	return filesystem::GetModifiedTime(in_path.c_str(), time) == Error::NONE;
}

// Out of the way, so that what cannot be read is not written over and can still be looked at.
[[nodiscard]] Error SetAside(const std::string& in_path)
{
	std::string newPath = in_path + ".broken";

	for (int number = 2; IsThere(newPath); ++number)
	{
		newPath = in_path + ".broken" + std::to_string(number);
	}

	return filesystem::RenameFile(in_path, newPath);
}

template <typename Chunks>
[[nodiscard]] Error WriteChunks(
	const std::string& in_path,
	const Chunks& in_chunks,
	const world::BlockTypes& in_blockTypes
)
{
	SavedChunks saved;
	std::unordered_map<uint16_t, world::BlockType> places;

	const auto renumber = [&](world::BlockType in_type, world::BlockType& out_type)
	{
		const auto next = static_cast<uint16_t>(saved.names.size());
		const auto [place, isNew] = places.try_emplace(in_type.value, world::BlockType{ next });

		if (isNew)
		{
			saved.names.push_back(in_blockTypes.Get(in_type).name);
		}

		out_type = place->second;
		return true;
	};

	for (const auto& [coord, packed] : in_chunks)
	{
		SavedChunk& chunk = saved.chunks.emplace_back();
		chunk.coord = coord;

		if (world::RenumberChunk(packed, renumber, chunk.packed) == false)
		{
			return Error::INVALID_DATA;
		}
	}

	std::vector<uint8_t> bytes;
	net::Write(saved, bytes);

	return filesystem::WriteFile(in_path.c_str(), bytes.data(), bytes.size());
}
}

std::string FindWorldFolder(const char* in_gameName, std::string_view in_worldName)
{
	const bool isPlain = std::all_of(in_worldName.begin(), in_worldName.end(), [](char in_character)
	{
		return (in_character >= 'a' && in_character <= 'z') || (in_character >= 'A' && in_character <= 'Z') ||
			(in_character >= '0' && in_character <= '9') || in_character == '-' || in_character == '_';
	});

	if (isPlain == false || in_worldName.empty())
	{
		SOLAR_LOG_ERR(CORE, "A world's name can only have letters, digits, - and _, unlike \"{}\"", in_worldName);
		return {};
	}

	const std::string folder = filesystem::GetUserFolder(in_gameName);

	return folder.empty() ? folder : folder + "worlds/" + std::string(in_worldName);
}

Error WorldSave::Open(std::string in_folder, world::WorldState& inout_world)
{
	folder = std::move(in_folder);

	if (const Error error = filesystem::MakeFolder(folder + "/chunks"); error != Error::NONE)
	{
		return error;
	}

	const bool isOurs = lock.TryTake(folder + "/open");

	if (isOurs == false)
	{
		SOLAR_LOG_WARN(CORE, "Another game has the world in {} open, so nothing will be saved here", folder);
	}

	std::vector<std::string> names;
	const std::string chunksFolder = folder + "/chunks";

	if (const Error error = filesystem::ListFiles(chunksFolder.c_str(), CHUNKS_EXTENSION, names); error != Error::NONE)
	{
		return error;
	}

	const std::string settingsPath = folder + "/world.toml";

	if (IsThere(settingsPath))
	{
		if (const Error error = ReadSettings(inout_world); error != Error::NONE)
		{
			return error;
		}
	}
	else if (names.empty() == false)
	{
		SOLAR_LOG_ERR(CORE, "{} is missing, so what the chunks beside it belong to is not known", settingsPath);
		return Error::INVALID_DATA;
	}
	else if (isOurs)
	{
		// The seed is text, as a number in TOML has a sign and would not hold every one.
		const std::string text =
			"format = " + std::to_string(FORMAT) + "\nseed = \"" + std::to_string(inout_world.seed) + "\"\n";

		if (const Error error = filesystem::WriteFile(settingsPath.c_str(), text.data(), text.size());
			error != Error::NONE)
		{
			return error;
		}
	}

	canWrite = isOurs;

	for (const std::string& name : names)
	{
		if (ReadChunks(name, inout_world) == Error::NONE)
		{
			continue;
		}

		const std::string path = chunksFolder + "/" + name + std::string(CHUNKS_EXTENSION);
		SOLAR_LOG_ERR(CORE, "{} cannot be read, so the land there is as it was made", path);

		if (canWrite && SetAside(path) != Error::NONE)
		{
			canWrite = false;
		}
	}

	SOLAR_LOG_INFO(CORE, "Opened the world in {}", folder);

	return Error::NONE;
}

Error WorldSave::ReadSettings(world::WorldState& inout_world)
{
	const std::string path = folder + "/world.toml";
	toml::table table;
	int64_t format = 0;
	std::string seedText;

	if (const Error error = ReadToml(path, table); error != Error::NONE)
	{
		return error;
	}

	if (ReadValue(path, table, "format", "a whole number", format) == false)
	{
		return Error::INVALID_DATA;
	}

	if (format != FORMAT)
	{
		SOLAR_LOG_ERR(CORE, "{} has format {}, and this game reads {}", path, format, FORMAT);
		return Error::INVALID_DATA;
	}

	if (ReadValue(path, table, "seed", "a whole number in quotes", seedText) == false)
	{
		return Error::INVALID_DATA;
	}

	uint64_t seed = 0;
	const char* const end = seedText.data() + seedText.size();
	const std::from_chars_result result = std::from_chars(seedText.data(), end, seed);

	if (result.ec != std::errc() || result.ptr != end)
	{
		SOLAR_LOG_ERR(CORE, "{}: seed should be a whole number in quotes", path);
		return Error::INVALID_DATA;
	}

	if (inout_world.seed != seed && inout_world.seed != world::defaultSeed)
	{
		SOLAR_LOG_WARN(CORE, "The world has the seed {} already, so {} is not used", seed, inout_world.seed);
	}

	inout_world.seed = seed;

	return Error::NONE;
}

Error WorldSave::ReadChunks(const std::string& in_name, world::WorldState& inout_world)
{
	const std::string path = folder + "/chunks/" + in_name + std::string(CHUNKS_EXTENSION);
	filesystem::Buffer file;

	if (const Error error = filesystem::ReadFile(path.c_str(), file); error != Error::NONE)
	{
		return error;
	}

	std::span<const uint8_t> bytes(file.data, file.bytes);
	SavedChunks saved;

	if (net::Read(bytes, saved) == false || bytes.empty() == false)
	{
		return Error::INVALID_DATA;
	}

	std::vector<world::BlockType> types(saved.names.size());

	for (size_t index = 0; index < types.size(); ++index)
	{
		if (inout_world.blockTypes.FindOrKeep(saved.names[index], types[index]) == false)
		{
			return Error::INVALID_DATA;
		}
	}

	const auto renumber = [&types](world::BlockType in_type, world::BlockType& out_type)
	{
		if (in_type.value >= types.size())
		{
			return false;
		}

		out_type = types[in_type.value];
		return true;
	};

	Chunks chunks;
	std::array<world::BlockEntry, world::chunkBlockCount> blocks;

	for (const SavedChunk& chunk : saved.chunks)
	{
		std::vector<uint8_t> packed;

		// Unpacked only to know that it can be.
		if (NameOf(FileOf(chunk.coord)) != in_name || world::RenumberChunk(chunk.packed, renumber, packed) == false ||
			world::UnpackChunk(packed, inout_world.blockTypes, blocks) == false)
		{
			return Error::INVALID_DATA;
		}

		chunks.insert_or_assign(chunk.coord, std::move(packed));
	}

	for (const auto& [coord, packed] : chunks)
	{
		inout_world.terrain.AddEdited(coord, packed);
		files[FileOf(coord)].insert_or_assign(coord, packed);
	}

	return Error::NONE;
}

void WorldSave::TakeChanges(world::WorldState& inout_world)
{
	for (const world::ChunkCoord& coord : inout_world.terrain.TakeUnsaved())
	{
		const world::ChunkCoord file = FileOf(coord);

		files[file].insert_or_assign(coord, inout_world.terrain.PackEdited(coord));
		unsaved.insert(file);
	}
}

void WorldSave::StartWriting(const world::BlockTypes& in_blockTypes)
{
	// Copies, so that the world can go on changing.
	std::vector<std::pair<world::ChunkCoord, Chunks>> changed;

	for (const world::ChunkCoord& file : std::exchange(unsaved, {}))
	{
		changed.emplace_back(file, files[file]);
	}

	writing = std::async(std::launch::async, [changed = std::move(changed), folder = folder, &in_blockTypes]
	{
		Places failed;

		for (const auto& [file, chunks] : changed)
		{
			const std::string path = folder + "/chunks/" + NameOf(file) + std::string(CHUNKS_EXTENSION);

			if (WriteChunks(path, chunks, in_blockTypes) != Error::NONE)
			{
				failed.insert(file);
			}
		}

		return failed;
	});
}

Error WorldSave::FinishWriting()
{
	if (writing.valid() == false)
	{
		return Error::NONE;
	}

	const Places failed = writing.get();
	unsaved.insert(failed.begin(), failed.end());

	return failed.empty() ? Error::NONE : Error::FILESYSTEM_FAILURE;
}

void WorldSave::Update(world::WorldState& inout_world)
{
	if (canWrite == false || inout_world.tick - lastSavedTick < TICKS_BETWEEN_SAVES)
	{
		return;
	}

	// The disk may be slow, and the game does not wait for it.
	if (writing.valid() && writing.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
	{
		return;
	}

	lastSavedTick = inout_world.tick;

	// The reason has been logged, and it is tried again now.
	(void)FinishWriting();
	TakeChanges(inout_world);

	if (unsaved.empty() == false)
	{
		StartWriting(inout_world.blockTypes);
	}
}

Error WorldSave::Save(world::WorldState& inout_world)
{
	if (canWrite == false)
	{
		return Error::FILESYSTEM_FAILURE;
	}

	(void)FinishWriting();
	TakeChanges(inout_world);
	StartWriting(inout_world.blockTypes);
	lastSavedTick = inout_world.tick;

	return FinishWriting();
}
}
