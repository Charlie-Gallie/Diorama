#include "solar/render/Renderer.hpp"

#include "CameraData.hpp"
#include "ChunkAge.hpp"
#include "CutawayData.hpp"
#include "EnvironmentData.hpp"
#include "FrameCapture.hpp"
#include "GpuResources.hpp"
#include "SceneShared.hlsli"
#include "solar/core/Assert.hpp"
#include "solar/core/Log.hpp"
#include "solar/platform/Window.hpp"
#include "solar/core/Filesystem.hpp"
#include "solar/voxel/Palette.hpp"
#include "solar/voxel/VoxelGrid.hpp"
#include "solar/world/Block.hpp"

#include <SDL3/SDL.h>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace solar
{
namespace
{
// Float rather than UNORM so lighting is not clamped at 1.0. Without the headroom the
// three light terms have to sum under one, which forces a weak key and loses the warm
// highlight exactly where it is strongest. Exposure, tonemap and the sRGB encode all
// happen in the present pass instead.
constexpr SDL_GPUTextureFormat sceneFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;

// A distance for each tile of the scene
constexpr SDL_GPUTextureFormat beamFormat = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;

using shader::coarseCell;

static_assert(
	sizeof(shader::ModelData) == 32 && sizeof(shader::InstanceData) == 48,
	"Vec4 must be four packed floats, as float4 is in HLSL"
);

static_assert(
	shader::voxelsPerMetre == world::voxelsPerMetre && shader::blockVoxels == world::blockVoxels && shader::chunkBlocks == world::chunkBlocks,
	"SceneShared.hlsli and solar/world/Block.hpp disagree on the size of a block or a chunk"
);

static_assert(sizeof(shader::SceneConstants) == 16 * (4 + 2 * (1 + 2 * shader::cutawayCutLayers) + 1 + 1 + 2 + 2 + 2 + 2), "SceneConstants must be laid out in whole 16 byte rows, as in HLSL");

// Every layer of one of the two maps
constexpr size_t cutawayMapBytes = sizeof(uint32_t) * shader::cutawaySize * shader::cutawaySize * shader::cutawayLayers;

// The light of one of the two
constexpr size_t roomLightBytes = static_cast<size_t>(shader::roomLightHeight) * shader::cutawaySize * shader::cutawaySize;

// Room for how far every block that can fade has, with some to spare as the columns of a box start at a number of their own
constexpr size_t fadeBytes = static_cast<size_t>(BlockFades::columnCount) * (BlockFades::height + 32);

// What is added up to get the other two runs of a group's colours, as SceneShared.hlsli describes
struct SurfaceSums
{
	std::array<Vec4, shader::patternColours> colors{};
	std::array<Vec3, shader::patternColours> facings{};
};

// Adds one pattern. Only the voxels that have a face to the air, or the hidden middle of a block would count
void AddSurfaces(const voxel::VoxelGrid& in_grid, const voxel::Palette& in_palette, SurfaceSums& inout_sums)
{
	// Wide enough to take in a stone or a course of tiles with the joint around it
	constexpr int reach = 2;

	const IVec3& size = in_grid.size;

	const auto materialAt = [&](const IVec3& in_voxel)
	{
		const bool isInside = glm::all(glm::greaterThanEqual(in_voxel, IVec3(0))) && glm::all(glm::lessThan(in_voxel, size));
		return isInside ? in_grid.materials[voxel::VoxelIndex(size, in_voxel.x, in_voxel.y, in_voxel.z)] : uint8_t{ 0 };
	};

	constexpr std::array<IVec3, 6> sides = { IVec3(1, 0, 0), IVec3(-1, 0, 0), IVec3(0, 1, 0), IVec3(0, -1, 0), IVec3(0, 0, 1), IVec3(0, 0, -1) };

	// Only faces inside the block's own space, since the ones on its outside usually have a neighbour
	std::vector<Vec4> surface(in_grid.materials.size(), Vec4(0.0f));

	// What each of those adds to the ones around it, which is nothing for the rest
	std::vector<Vec4> colors(in_grid.materials.size(), Vec4(0.0f));

	const auto forEachVoxel = [](const IVec3& in_min, const IVec3& in_max, const auto& in_visit)
	{
		for (int z = in_min.z; z < in_max.z; ++z)
		{
			for (int y = in_min.y; y < in_max.y; ++y)
			{
				for (int x = in_min.x; x < in_max.x; ++x)
				{
					in_visit(IVec3(x, y, z));
				}
			}
		}
	};

	forEachVoxel(IVec3(0), size, [&](const IVec3& in_voxel)
	{
		const size_t material = materialAt(in_voxel);

		if (material == 0)
		{
			return;
		}

		const size_t index = voxel::VoxelIndex(size, in_voxel.x, in_voxel.y, in_voxel.z);
		Vec4& faces = surface[index];

		for (const IVec3& side : sides)
		{
			const IVec3 beside = in_voxel + side;
			const bool isInside = glm::all(glm::greaterThanEqual(beside, IVec3(0))) && glm::all(glm::lessThan(beside, size));

			if (materialAt(beside) == 0)
			{
				faces += Vec4(isInside ? Vec3(side) : Vec3(0.0f), 1.0f);
			}
		}

		if (faces.w > 0.0f)
		{
			colors[index] = Vec4(Vec3(in_palette.colours[material]), 1.0f);
		}
	});

	forEachVoxel(IVec3(0), size, [&](const IVec3& in_voxel)
	{
		if (surface[voxel::VoxelIndex(size, in_voxel.x, in_voxel.y, in_voxel.z)].w <= 0.0f)
		{
			return;
		}

		const IVec3 from = glm::max(in_voxel - reach, IVec3(0));
		const IVec3 to = glm::min(in_voxel + reach + 1, size);
		Vec4 color(0.0f);
		Vec4 facing(0.0f);

		// A row at a time, as this is most of what it takes to load a block
		for (int z = from.z; z < to.z; ++z)
		{
			for (int y = from.y; y < to.y; ++y)
			{
				const size_t row = voxel::VoxelIndex(size, 0, y, z);

				for (size_t x = static_cast<size_t>(from.x); x < static_cast<size_t>(to.x); ++x)
				{
					color += colors[row + x];
					facing += surface[row + x];
				}
			}
		}

		const size_t material = materialAt(in_voxel);
		inout_sums.colors[material] += color;
		inout_sums.facings[material] += Vec3(facing);
	});
}

void AverageSurfaces(
	const SurfaceSums& in_sums,
	const voxel::Palette& in_palette,
	Vec4* out_averages,
	Vec4* out_facings
)
{
	for (size_t material = 0; material < in_sums.colors.size(); ++material)
	{
		const float count = in_sums.colors[material].w;
		const float length = glm::length(in_sums.facings[material]);

		out_averages[material] = count > 0.0f ? in_sums.colors[material] / count : in_palette.colours[material];

		// Only a slope faces a way that none of its voxels do. Anything flatter keeps the face that was hit
		const Vec3 facing = length > 0.0f ? in_sums.facings[material] / length : Vec3(0.0f);
		const Vec3 along = glm::abs(facing);
		const bool isSlope = count > 0.0f && length / count > 0.3f && glm::max(along.x, glm::max(along.y, along.z)) < 0.9f;

		out_facings[material] = Vec4(facing, isSlope ? 1.0f : 0.0f);
	}
}

// A block's variant is picked from its world position, so a field of one type does not repeat
// and the same block is always drawn the same way
uint32_t HashBlock(int64_t in_x, int64_t in_y, int64_t in_z)
{
	uint32_t hash = static_cast<uint32_t>(in_x) * 73856093u ^ static_cast<uint32_t>(in_y) * 19349663u ^ static_cast<uint32_t>(in_z) * 83492791u;
	hash ^= hash >> 13;
	hash *= 1274126177u;

	return hash ^ (hash >> 16);
}

constexpr IVec3 terrainSlots = { shader::terrainSlotsX, shader::terrainSlotsY, shader::terrainSlotsZ };

constexpr bool IsPowerOfTwo(int in_value)
{
	return in_value > 0 && (in_value & (in_value - 1)) == 0;
}

// The shader wraps a position to its slot with a mask rather than a modulo
static_assert(
	IsPowerOfTwo(shader::terrainSlotsX) && IsPowerOfTwo(shader::terrainSlotsY) && IsPowerOfTwo(shader::terrainSlotsZ) && IsPowerOfTwo(shader::chunkBlocks),
	"The terrain slot counts and the chunk size must be powers of two"
);

// Metres along one side of a chunk
constexpr float chunkMetres = static_cast<float>(world::chunkBlocks * world::blockVoxels) / world::voxelsPerMetre;

// Which slot a chunk lives in along one axis. Wraps both ways, so chunk -1 is in the last slot
int WrapSlot(int in_value, int in_count)
{
	return ((in_value % in_count) + in_count) % in_count;
}

// Blocks along each side of the resident terrain
constexpr int terrainBlocksX = shader::terrainSlotsX * world::chunkBlocks;
constexpr int terrainBlocksY = shader::terrainSlotsY * world::chunkBlocks;
constexpr int terrainBlocksZ = shader::terrainSlotsZ * world::chunkBlocks;

// How far an air block's distance to the nearest solid block is measured, in blocks. Larger
// lets a ray high above the ground cross more of it in one jump, and costs more to work out.
// TerrainDistance.hlsli works it out and has its own copy of this
constexpr int blockDistanceLimit = 15;

static_assert(blockDistanceLimit < (1 << (32 - shader::gpuBlockDistanceShift)), "The distance limit must fit in its bits of a block entry");

// An air block with nothing solid anywhere near it, which is what the terrain holds before any
// chunk arrives
constexpr uint32_t openAir = static_cast<uint32_t>(blockDistanceLimit) << shader::gpuBlockDistanceShift;

// An air block in a chunk that has come into the region and not arrived yet. Its neighbours may
// be solid, so it claims nothing about them and a ray steps through it a block at a time
constexpr uint32_t unknownAir = uint32_t{ 1 } << shader::gpuBlockDistanceShift;

// The scratch volumes the distance passes write between them, and the most blocks along each side they can do at once,
// as they look the limit further on every side of a box that already goes that far around what has changed
constexpr int distanceScratchSize = 128;
constexpr int distanceBoxSize = distanceScratchSize - 4 * blockDistanceLimit - 2;

static_assert(world::chunkBlocks <= distanceBoxSize, "A chunk has to fit in the scratch volumes with the limit either side of its neighbourhood");

// The compute passes over the terrain run in groups of 4 cubed threads
constexpr int terrainGroupSize = 4;

// What a buffer that is filled every frame starts with, in bytes, before any frame has asked for more
constexpr size_t smallestFrameBuffer = 65536;

constexpr bool enableGpuDebug = SOLAR_GPU_VALIDATION_ENABLED;

// TODO: This will need to change/be ripped out
//
// The default should not be picked by this arbitrary order, and this isn't
// even the place setting the present mode, so the output is a preemptive
// claim which might not be true
SDL_GPUPresentMode PickPresentMode(SDL_GPUDevice* in_gpuDevice, SDL_Window* in_sdlWindow)
{
	bool supportsImmediate = SDL_WindowSupportsGPUPresentMode(in_gpuDevice, in_sdlWindow, SDL_GPU_PRESENTMODE_IMMEDIATE);
	bool supportsMailbox = SDL_WindowSupportsGPUPresentMode(in_gpuDevice, in_sdlWindow, SDL_GPU_PRESENTMODE_MAILBOX);

	SDL_GPUPresentMode presentMode = SDL_GPU_PRESENTMODE_VSYNC;

	if (supportsMailbox)
	{
		presentMode = SDL_GPU_PRESENTMODE_MAILBOX;
	}
	else if (supportsImmediate)
	{
		presentMode = SDL_GPU_PRESENTMODE_IMMEDIATE;
	}
	else
	{
		presentMode = SDL_GPU_PRESENTMODE_VSYNC;
	}

	return presentMode;
}

SDL_GPUTexture* CreateVoxelTexture(
	SDL_GPUDevice* in_gpuDevice,
	const IVec3& in_size,
	SDL_GPUTextureFormat in_format = SDL_GPU_TEXTUREFORMAT_R8_UINT,
	SDL_GPUTextureUsageFlags in_usage = SDL_GPU_TEXTUREUSAGE_GRAPHICS_STORAGE_READ
)
{
	SDL_GPUTextureCreateInfo info{};
	info.type = SDL_GPU_TEXTURETYPE_3D;
	info.format = in_format;
	info.usage = in_usage;
	info.width = static_cast<Uint32>(in_size.x);
	info.height = static_cast<Uint32>(in_size.y);
	// Depth shares a field with array layer count for 2D arrays
	info.layer_count_or_depth = static_cast<Uint32>(in_size.z);
	info.num_levels = 1;

	return SDL_CreateGPUTexture(in_gpuDevice, &info);
}

// Copies bytes into a new transfer buffer ready for a copy pass to send on. Returned rather
// than released, because the caller owns the command buffer that will do the copy
GpuHandle<SDL_GPUTransferBuffer> StageBytes(SDL_GPUDevice* in_gpuDevice, const void* in_data, size_t in_bytes)
{
	SDL_GPUTransferBufferCreateInfo transferInfo{};
	transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
	transferInfo.size = static_cast<Uint32>(in_bytes);

	GpuHandle<SDL_GPUTransferBuffer> transferBuffer(
		in_gpuDevice, SDL_CreateGPUTransferBuffer(in_gpuDevice, &transferInfo)
	);

	if (transferBuffer.Get() == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to create transfer buffer: {}", SDL_GetError());
		return {};
	}

	void* mapped = SDL_MapGPUTransferBuffer(in_gpuDevice, transferBuffer.Get(), false);

	if (mapped == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to map transfer buffer: {}", SDL_GetError());
		return {};
	}

	SDL_memcpy(mapped, in_data, in_bytes);
	SDL_UnmapGPUTransferBuffer(in_gpuDevice, transferBuffer.Get());

	return transferBuffer;
}

GpuHandle<SDL_GPUTransferBuffer> UploadVoxels(
	SDL_GPUDevice* in_gpuDevice,
	SDL_GPUCopyPass* in_copyPass,
	SDL_GPUTexture* in_texture,
	const std::vector<uint8_t>& in_data,
	const IVec3& in_size,
	int in_offsetZ
)
{
	GpuHandle<SDL_GPUTransferBuffer> transferBuffer = StageBytes(in_gpuDevice, in_data.data(), in_data.size());

	if (transferBuffer.Get() == nullptr)
	{
		return {};
	}

	SDL_GPUTextureTransferInfo source{};
	source.transfer_buffer = transferBuffer.Get();

	SDL_GPUTextureRegion destination{};
	destination.texture = in_texture;
	destination.z = static_cast<Uint32>(in_offsetZ);
	destination.w = static_cast<Uint32>(in_size.x);
	destination.h = static_cast<Uint32>(in_size.y);
	destination.d = static_cast<Uint32>(in_size.z);

	SDL_UploadToGPUTexture(in_copyPass, &source, &destination, false);

	return transferBuffer;
}

// Copies one box of texels into a texture at in_offset. in_data holds exactly that box, X varying
// fastest
GpuHandle<SDL_GPUTransferBuffer> UploadRegion(
	SDL_GPUDevice* in_gpuDevice,
	SDL_GPUCopyPass* in_copyPass,
	SDL_GPUTexture* in_texture,
	const void* in_data,
	size_t in_bytes,
	const IVec3& in_offset,
	const IVec3& in_size
)
{
	GpuHandle<SDL_GPUTransferBuffer> transferBuffer = StageBytes(in_gpuDevice, in_data, in_bytes);

	if (transferBuffer.Get() == nullptr)
	{
		return {};
	}

	SDL_GPUTextureTransferInfo source{};
	source.transfer_buffer = transferBuffer.Get();

	SDL_GPUTextureRegion destination{};
	destination.texture = in_texture;
	destination.x = static_cast<Uint32>(in_offset.x);
	destination.y = static_cast<Uint32>(in_offset.y);
	destination.z = static_cast<Uint32>(in_offset.z);
	destination.w = static_cast<Uint32>(in_size.x);
	destination.h = static_cast<Uint32>(in_size.y);
	destination.d = static_cast<Uint32>(in_size.z);

	SDL_UploadToGPUTexture(in_copyPass, &source, &destination, false);

	return transferBuffer;
}

GpuHandle<SDL_GPUTransferBuffer> UploadBuffer(
	SDL_GPUDevice* in_gpuDevice,
	SDL_GPUCopyPass* in_copyPass,
	SDL_GPUBuffer* in_buffer,
	const void* in_data,
	size_t in_bytes
)
{
	GpuHandle<SDL_GPUTransferBuffer> transferBuffer = StageBytes(in_gpuDevice, in_data, in_bytes);

	if (transferBuffer.Get() == nullptr)
	{
		return {};
	}

	SDL_GPUTransferBufferLocation source{};
	source.transfer_buffer = transferBuffer.Get();

	SDL_GPUBufferRegion destination{};
	destination.buffer = in_buffer;
	destination.size = static_cast<Uint32>(in_bytes);

	SDL_UploadToGPUBuffer(in_copyPass, &source, &destination, false);

	return transferBuffer;
}

GpuHandle<SDL_GPUBuffer> CreateStorageBuffer(SDL_GPUDevice* in_gpuDevice, size_t in_bytes, SDL_GPUBufferUsageFlags in_usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ)
{
	SDL_GPUBufferCreateInfo info{};
	info.usage = in_usage;
	info.size = static_cast<Uint32>(in_bytes);

	return GpuHandle<SDL_GPUBuffer>(in_gpuDevice, SDL_CreateGPUBuffer(in_gpuDevice, &info));
}

// Whether every pattern is there and the right size, and every look only names patterns that are
bool AreUsable(std::span<const BlockPattern> in_patterns, std::span<const BlockLook> in_looks)
{
	// The GPU entry holds the pattern plus one in 16 bits
	if (in_patterns.size() > shader::gpuBlockPatternMask)
	{
		SOLAR_LOG_ERR(
			RENDER, "{} block patterns is more than the {} a block entry can name",
			in_patterns.size(), shader::gpuBlockPatternMask
		);
		return false;
	}

	if (in_patterns.size() % BlockPattern::groupSize != 0)
	{
		SOLAR_LOG_ERR(RENDER, "Block patterns should come in groups of {}", BlockPattern::groupSize);
		return false;
	}

	for (const BlockPattern& pattern : in_patterns)
	{
		if (pattern.grid == nullptr || pattern.palette == nullptr || pattern.grid->size != IVec3(world::blockVoxels))
		{
			SOLAR_LOG_ERR(
				RENDER, "A block pattern is missing, or is not {} voxels along each side", world::blockVoxels
			);
			return false;
		}
	}

	for (const BlockLook& look : in_looks)
	{
		if (look.firstPattern < 0 || look.variantCount < 0 || look.firstPattern % BlockPattern::groupSize != 0 ||
			(look.aged > 0.0f && look.variantCount != agedPatternCount) ||
			static_cast<size_t>(look.firstPattern) + static_cast<size_t>(look.variantCount) > in_patterns.size())
		{
			SOLAR_LOG_ERR(RENDER, "A block type names patterns that do not exist, or not as they should be");
			return false;
		}
	}

	return true;
}

// What one group's colors take in the buffer
constexpr size_t groupColorBytes = sizeof(Vec4) * shader::patternColours * shader::patternRuns;

static_assert(BlockPattern::groupSize == shader::patternsInGroup);

// What the colors of so many patterns take
constexpr size_t ColorBytesOf(int in_patternCount)
{
	return static_cast<size_t>(in_patternCount / BlockPattern::groupSize) * groupColorBytes;
}

// Works out the colors of every group. Those next to each other with the same palette get the same averages, or one
// block would change color from the next in the distance
std::vector<Vec4> MakeGroupColors(std::span<const BlockPattern> in_patterns)
{
	// Enough to be fair to them all
	constexpr size_t mostSampled = 8;
	constexpr size_t groupColors = static_cast<size_t>(shader::patternColours) * shader::patternRuns;

	std::vector<Vec4> colors;
	colors.reserve(in_patterns.size() / BlockPattern::groupSize * groupColors);

	for (size_t first = 0; first < in_patterns.size();)
	{
		const voxel::Palette& palette = *in_patterns[first].palette;
		size_t end = first;

		while (end < in_patterns.size() && in_patterns[end].palette == &palette)
		{
			end += BlockPattern::groupSize;
		}

		const size_t stride = std::max<size_t>((end - first) / mostSampled, 1);
		SurfaceSums sums;

		for (size_t index = first; index < end; index += stride)
		{
			AddSurfaces(*in_patterns[index].grid, palette, sums);
		}

		std::vector<Vec4> group(groupColors);
		std::copy(palette.colours.begin(), palette.colours.end(), group.begin());
		AverageSurfaces(
			sums, palette, group.data() + shader::patternColours, group.data() + 2 * shader::patternColours
		);

		for (; first < end; first += BlockPattern::groupSize)
		{
			colors.insert(colors.end(), group.begin(), group.end());
		}
	}

	return colors;
}

// Copies patterns into a library from in_first on. One transfer buffer holds them all, as a driver only allows so many
[[nodiscard]] bool UploadPatterns(
	SDL_GPUDevice* in_gpuDevice,
	SDL_GPUCopyPass* in_copyPass,
	const PatternLibrary& in_library,
	int in_first,
	std::span<const BlockPattern> in_patterns
)
{
	constexpr size_t side = world::blockVoxels;
	constexpr size_t voxelBytes = side * side * side;

	// As many as lie next to each other along X go as one, as each region costs about as much however large it is
	struct Row
	{
		size_t first = 0;
		size_t count = 0;
	};

	std::vector<Row> rows;

	for (size_t first = 0; first < in_patterns.size(); first += rows.back().count)
	{
		const size_t column = (static_cast<size_t>(in_first) + first) % shader::patternTiles;
		const size_t count = std::min(shader::patternTiles - column, in_patterns.size() - first);
		rows.push_back({ .first = first, .count = count });
	}

	const size_t colorsStart = in_patterns.size() * voxelBytes;
	const std::vector<Vec4> colors = MakeGroupColors(in_patterns);
	const size_t colorBytes = colors.size() * sizeof(Vec4);
	std::vector<uint8_t> bytes(colorsStart + colorBytes);

	for (const Row& row : rows)
	{
		uint8_t* out = bytes.data() + row.first * voxelBytes;

		for (size_t line = 0; line < side * side; ++line)
		{
			for (size_t index = row.first; index < row.first + row.count; ++index, out += side)
			{
				SDL_memcpy(out, in_patterns[index].grid->materials.data() + line * side, side);
			}
		}
	}

	SDL_memcpy(bytes.data() + colorsStart, colors.data(), colorBytes);

	const GpuHandle<SDL_GPUTransferBuffer> transfer = StageBytes(in_gpuDevice, bytes.data(), bytes.size());

	if (transfer.Get() == nullptr)
	{
		return false;
	}

	for (const Row& row : rows)
	{
		// Tiled across X first, then Y, then Z, so that thousands stay well inside every axis limit
		const int place = in_first + static_cast<int>(row.first);

		SDL_GPUTextureTransferInfo source{};
		source.transfer_buffer = transfer.Get();
		source.offset = static_cast<Uint32>(row.first * voxelBytes);

		SDL_GPUTextureRegion destination{};
		destination.texture = in_library.texture.Get();
		destination.x = static_cast<Uint32>(place % shader::patternTiles * world::blockVoxels);
		destination.y = static_cast<Uint32>(place / shader::patternTiles % shader::patternTiles * world::blockVoxels);
		destination.z = static_cast<Uint32>(place / (shader::patternTiles * shader::patternTiles) * world::blockVoxels);
		destination.w = static_cast<Uint32>(row.count * side);
		destination.h = world::blockVoxels;
		destination.d = world::blockVoxels;

		SDL_UploadToGPUTexture(in_copyPass, &source, &destination, false);
	}

	SDL_GPUTransferBufferLocation source{};
	source.transfer_buffer = transfer.Get();
	source.offset = static_cast<Uint32>(colorsStart);

	SDL_GPUBufferRegion destination{};
	destination.buffer = in_library.colors.Get();
	destination.offset = static_cast<Uint32>(ColorBytesOf(in_first));
	destination.size = static_cast<Uint32>(colorBytes);

	SDL_UploadToGPUBuffer(in_copyPass, &source, &destination, false);

	return true;
}

// Makes a library of in_patterns, after those of in_old if there is one. in_old gives up its texture and buffer if
// there is room left in them, and is copied into larger ones if not
[[nodiscard]] bool MakeLibrary(
	SDL_GPUDevice* in_gpuDevice,
	PatternLibrary* inout_old,
	std::span<const BlockPattern> in_patterns,
	PatternLibrary& out_library
)
{
	// One layer of tiles
	constexpr int fewest = shader::patternTiles * shader::patternTiles;

	const int first = inout_old != nullptr ? inout_old->count : 0;
	const int count = first + static_cast<int>(in_patterns.size());
	const bool hasRoom = inout_old != nullptr && count <= inout_old->capacity;

	PatternLibrary grown;

	if (hasRoom == false)
	{
		// Doubled, so that one added now and then is rarely the one that has to copy the rest
		grown.capacity = fewest;

		while (grown.capacity < count)
		{
			grown.capacity *= 2;
		}

		const IVec3 tiles(shader::patternTiles, shader::patternTiles, grown.capacity / fewest);
		const IVec3 size = tiles * world::blockVoxels;

		grown.texture = GpuHandle<SDL_GPUTexture>(in_gpuDevice, CreateVoxelTexture(in_gpuDevice, size));
		grown.colors = CreateStorageBuffer(in_gpuDevice, ColorBytesOf(grown.capacity));

		if (grown.texture.Get() == nullptr || grown.colors.Get() == nullptr)
		{
			SOLAR_LOG_ERR(RENDER, "Failed to create the block pattern library: {}", SDL_GetError());
			return false;
		}
	}

	SDL_GPUCommandBuffer* const commandBuffer = SDL_AcquireGPUCommandBuffer(in_gpuDevice);

	if (commandBuffer == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to acquire a command buffer for the block patterns: {}", SDL_GetError());
		return false;
	}

	SDL_GPUCopyPass* const copyPass = SDL_BeginGPUCopyPass(commandBuffer);

	if (hasRoom == false && first > 0)
	{
		const SDL_GPUTextureLocation oldTexture{ .texture = inout_old->texture.Get() };
		const SDL_GPUTextureLocation newTexture{ .texture = grown.texture.Get() };
		const SDL_GPUBufferLocation oldColors{ .buffer = inout_old->colors.Get() };
		const SDL_GPUBufferLocation newColors{ .buffer = grown.colors.Get() };
		constexpr Uint32 side = shader::patternTiles * world::blockVoxels;

		SDL_CopyGPUTextureToTexture(
			copyPass, &oldTexture, &newTexture, side, side,
			static_cast<Uint32>(inout_old->capacity / fewest * world::blockVoxels), false
		);
		SDL_CopyGPUBufferToBuffer(
			copyPass, &oldColors, &newColors,
			static_cast<Uint32>(ColorBytesOf(first)), false
		);
	}

	const bool isUploaded = UploadPatterns(in_gpuDevice, copyPass, hasRoom ? *inout_old : grown, first, in_patterns);

	SDL_EndGPUCopyPass(copyPass);
	SDL_SubmitGPUCommandBuffer(commandBuffer);

	if (isUploaded == false)
	{
		return false;
	}

	out_library = hasRoom ? std::move(*inout_old) : std::move(grown);
	out_library.count = count;

	return true;
}

// Doubles rather than fitting exactly, so a scene that keeps growing does not recreate the
// buffer every frame
[[nodiscard]] bool EnsureCapacity(SDL_GPUDevice* in_gpuDevice, FrameBuffer& inout_buffer, size_t in_bytes)
{
	if (in_bytes <= inout_buffer.capacity)
	{
		return true;
	}

	const size_t capacity = std::max(in_bytes, std::max(inout_buffer.capacity * 2, smallestFrameBuffer));

	SDL_GPUTransferBufferCreateInfo transferInfo{};
	transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
	transferInfo.size = static_cast<Uint32>(capacity);

	GpuHandle<SDL_GPUBuffer> buffer = CreateStorageBuffer(in_gpuDevice, capacity);
	GpuHandle<SDL_GPUTransferBuffer> transfer(in_gpuDevice, SDL_CreateGPUTransferBuffer(in_gpuDevice, &transferInfo));

	if (buffer.Get() == nullptr || transfer.Get() == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to make room for {} bytes of instances: {}", capacity, SDL_GetError());
		return false;
	}

	inout_buffer.buffer = std::move(buffer);
	inout_buffer.transfer = std::move(transfer);
	inout_buffer.capacity = capacity;

	return true;
}

// Starts filling a buffer again, or gives null if it cannot be. Cycled, so a frame still in flight keeps the copy it was given
[[nodiscard]] void* MapFrameBuffer(SDL_GPUDevice* in_gpuDevice, FrameBuffer& inout_buffer, size_t in_bytes)
{
	if (EnsureCapacity(in_gpuDevice, inout_buffer, in_bytes) == false)
	{
		return nullptr;
	}

	void* const mapped = SDL_MapGPUTransferBuffer(in_gpuDevice, inout_buffer.transfer.Get(), true);

	if (mapped == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to map a transfer buffer for instances: {}", SDL_GetError());
	}

	return mapped;
}

// Sends what it was filled with through a copy pass, so this has to happen outside any render pass
void UploadFrameBuffer(SDL_GPUDevice* in_gpuDevice, SDL_GPUCommandBuffer* in_commandBuffer, const FrameBuffer& in_buffer, size_t in_bytes)
{
	SDL_UnmapGPUTransferBuffer(in_gpuDevice, in_buffer.transfer.Get());

	SDL_GPUTransferBufferLocation source{};
	source.transfer_buffer = in_buffer.transfer.Get();

	SDL_GPUBufferRegion destination{};
	destination.buffer = in_buffer.buffer.Get();
	destination.size = static_cast<Uint32>(in_bytes);

	SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(in_commandBuffer);
	SDL_UploadToGPUBuffer(copyPass, &source, &destination, true);
	SDL_EndGPUCopyPass(copyPass);
}

// Each instance reduced to what the shader needs and sorted nearest first
void BuildInstances(
	GpuResources& inout_gpu,
	const VoxelInstance* in_instances,
	int in_instanceCount,
	const Vec3& in_cameraPosition,
	const Vec3& in_origin
)
{
	const std::vector<LoadedModel>& models = inout_gpu.loadedModels;
	std::vector<SortedInstance>& sorted = inout_gpu.sortedInstances;

	sorted.clear();

	if (in_instances == nullptr || models.empty())
	{
		return;
	}

	const int lastModel = static_cast<int>(models.size()) - 1;

	for (int index = 0; index < in_instanceCount; ++index)
	{
		const VoxelInstance& instance = in_instances[index];

		if (instance.isShown == false && instance.wasShown == false && instance.showsThrough == false)
		{
			continue;
		}

		// Clamped rather than rejected, so a bad index draws the first model instead of
		// reading past the end of the buffer in the shader
		const int model = glm::clamp(instance.model, 0, lastModel);

		// Floored rather than trusted, since a zero would collapse the model to nothing and
		// then be divided by. The sphere has to agree with it, so it is taken once
		const float scale = glm::max(instance.scale, 0.0001f);

		// The box is centred on x and z and rises from the base, so its middle sits directly
		// above the position - and a yaw turns that point onto itself, so the centre needs no
		// rotation. Nor does the radius, which is half the box diagonal either way
		const Vec3 extent = Vec3(models[model].size) * (models[model].voxelSize * scale);

		// Measured from the same origin as everything else the shader sees
		const Vec3 position = instance.position - in_origin;

		const Vec3 sphereCentre = position + Vec3(0.0f, extent.y * 0.5f, 0.0f);
		const float sphereRadius = 0.5f * glm::length(extent);

		const int flags = (instance.isShown ? shader::instanceInCurrent : 0) | (instance.wasShown ? shader::instanceInLast : 0) | (instance.isInRoom ? shader::instanceInRoom : 0) | (instance.fade << shader::instanceFadeShift);

		SortedInstance entry;
		entry.data.transform = Vec4(position, static_cast<float>(model));

		// Taken once here rather than per pixel, which is the only reason the yaw is not
		// simply handed over as an angle
		entry.data.rotation = Vec4(glm::sin(instance.yaw), glm::cos(instance.yaw), scale, static_cast<float>(flags));

		entry.data.sphere = Vec4(sphereCentre, sphereRadius);
		entry.distance = glm::length(sphereCentre - in_cameraPosition) - sphereRadius;
		entry.showsThrough = instance.showsThrough;

		sorted.push_back(entry);
	}

	// Nearest first, so a camera ray finds its closest hit early and every instance behind it
	// is then turned away by comparison instead of being traversed. The sphere test cannot do
	// that on its own, because until something has been hit there is no distance to beat.
	// Shadow rays travel a different way and gain nothing from this order, but lose nothing
	// to it either
	std::sort(sorted.begin(), sorted.end(), [](const SortedInstance& in_a, const SortedInstance& in_b)
	{
		return in_a.distance < in_b.distance;
	});
}

// Any two directions square to the sun and to each other will do
std::array<Vec3, 2> GetSunPlane(const Vec3& in_sunDirection)
{
	const Vec3 aside = std::abs(in_sunDirection.y) > 0.9f ? Vec3(1.0f, 0.0f, 0.0f) : Vec3(0.0f, 1.0f, 0.0f);
	const Vec3 sunX = glm::normalize(glm::cross(aside, in_sunDirection));

	return { sunX, glm::cross(in_sunDirection, sunX) };
}

// Where the square of beams from the sun lies. It follows the middle of the terrain that is loaded, in large steps so that it
// does not have to be worked out again for every one the player takes
void PlaceSunBeams(const Vec3& in_sunDirection, const Vec3& in_centre, const Vec3& in_origin, shader::SceneConstants& out_scene)
{
	constexpr int step = shader::sunBeamTiles / 8;
	const std::array<Vec3, 2> plane = GetSunPlane(in_sunDirection);

	const auto place = [&](const Vec3& in_axis)
	{
		const float middle = glm::dot(in_centre, in_axis) / shader::sunBeamTile;
		const float lowest = glm::round(middle / step) * step - shader::sunBeamTiles / 2;

		return Vec4(in_axis / shader::sunBeamTile, glm::dot(in_origin, in_axis) / shader::sunBeamTile - lowest);
	};

	out_scene.sunBeamX = place(plane[0]);
	out_scene.sunBeamY = place(plane[1]);
}

// The tiles along one axis of the screen that a sphere covers, from how far across its centre is, how far ahead, and how
// many tiles there are to a slope of one. Exact seen from above or from the side, which is a little more than it covers
glm::ivec2 FindTilesAcross(float in_across, float in_ahead, float in_radius, float in_tilesPerSlope, int in_tiles)
{
	// To spare for rounding, and for each frame aiming at a slightly different place in the pixel
	constexpr float margin = 0.1f;
	constexpr float steepest = glm::half_pi<float>() - 0.001f;

	const float distance = glm::length(Vec2(in_across, in_ahead));

	if (distance <= in_radius)
	{
		return { 0, in_tiles - 1 };
	}

	const float middle = std::atan2(in_across, in_ahead);
	const float reach = glm::asin(in_radius / distance);

	if (middle - reach >= steepest || middle + reach <= -steepest)
	{
		return { 0, -1 };
	}

	const float half = 0.5f * static_cast<float>(in_tiles);
	const float first = half + glm::tan(glm::max(middle - reach, -steepest)) * in_tilesPerSlope - margin;
	const float last = half + glm::tan(glm::min(middle + reach, steepest)) * in_tilesPerSlope + margin;

	if (last < 0.0f || first >= static_cast<float>(in_tiles))
	{
		return { 0, -1 };
	}

	return {
		static_cast<int>(glm::max(first, 0.0f)),
		static_cast<int>(glm::min(last, static_cast<float>(in_tiles - 1))),
	};
}

// Lists the instances that could be met from each tile of the screen, and of the plane facing the sun, so a ray only looks
// for those. They stay nearest first within a list
void ListInstances(
	GpuResources& inout_gpu,
	const Camera& in_camera,
	float in_aspect,
	const Vec3& in_sunDirection,
	shader::SceneConstants& out_scene
)
{
	const std::vector<SortedInstance>& instances = inout_gpu.sortedInstances;
	std::vector<InstanceReach>& reaches = inout_gpu.instanceReaches;
	std::vector<uint32_t>& lists = inout_gpu.tileLists;

	const CameraBasis basis = GetCameraBasis(in_camera);
	const float scale = glm::tan(in_camera.fovY * 0.5f);
	const Vec2 tilesPerSlope = Vec2(shader::viewTilesX / in_aspect, shader::viewTilesY) * 0.5f / scale;

	const auto [sunX, sunY] = GetSunPlane(in_sunDirection);

	// Only as wide as the instances reach, so the tiles are as small as they can be
	Vec2 sunMin(std::numeric_limits<float>::max());
	Vec2 sunMax(std::numeric_limits<float>::lowest());

	const auto onSunPlane = [&](const Vec4& in_sphere)
	{
		return Vec2(glm::dot(Vec3(in_sphere), sunX), glm::dot(Vec3(in_sphere), sunY));
	};

	for (const SortedInstance& instance : instances)
	{
		const Vec4& sphere = instance.data.sphere;

		sunMin = glm::min(sunMin, onSunPlane(sphere) - sphere.w);
		sunMax = glm::max(sunMax, onSunPlane(sphere) + sphere.w);
	}

	const Vec2 sunScale = instances.empty() ? Vec2(0.0f) : Vec2(static_cast<float>(shader::sunTiles)) / glm::max(sunMax - sunMin, Vec2(0.01f));

	// How many there are in each tile is counted one place along, and adding those up gives where each list begins
	lists.assign(static_cast<size_t>(shader::instanceTileCount) + 1, 0);
	reaches.clear();

	const auto forEachTile = [](const InstanceReach& in_reach, const auto& in_function)
	{
		for (int y = in_reach.viewFirst.y; y <= in_reach.viewLast.y; ++y)
		{
			for (int x = in_reach.viewFirst.x; x <= in_reach.viewLast.x; ++x)
			{
				in_function(static_cast<size_t>(y * shader::viewTilesX + x));
			}
		}

		for (int y = in_reach.sunFirst.y; y <= in_reach.sunLast.y; ++y)
		{
			for (int x = in_reach.sunFirst.x; x <= in_reach.sunLast.x; ++x)
			{
				in_function(static_cast<size_t>(shader::firstSunTile + y * shader::sunTiles + x));
			}
		}
	};

	for (const SortedInstance& instance : instances)
	{
		// A little to spare for rounding, here and in the shader
		constexpr float margin = 0.01f;

		const Vec4& sphere = instance.data.sphere;
		const float radius = sphere.w + margin;
		const Vec3 toCentre = Vec3(sphere) - in_camera.position;
		const float ahead = glm::dot(toCentre, basis.forward);

		const glm::ivec2 columns = FindTilesAcross(glm::dot(toCentre, basis.right), ahead, radius, tilesPerSlope.x, shader::viewTilesX);
		const glm::ivec2 rows = FindTilesAcross(-glm::dot(toCentre, basis.up), ahead, radius, tilesPerSlope.y, shader::viewTilesY);

		InstanceReach reach;
		reach.viewFirst = { columns.x, rows.x };
		reach.viewLast = { columns.y, rows.y };
		reach.sunFirst = glm::clamp(glm::ivec2(glm::floor((onSunPlane(sphere) - radius - sunMin) * sunScale)), 0, shader::sunTiles - 1);
		reach.sunLast = glm::clamp(glm::ivec2(glm::floor((onSunPlane(sphere) + radius - sunMin) * sunScale)), 0, shader::sunTiles - 1);

		reaches.push_back(reach);
		forEachTile(reach, [&](size_t in_tile)
		{
			++lists[in_tile + 1];
		});
	}

	lists[0] = static_cast<uint32_t>(shader::instanceTileCount) + 1;
	std::partial_sum(lists.begin(), lists.end(), lists.begin());
	lists.resize(lists.back());

	// Each list is filled from where it begins, which leaves its beginning where the next one's should be
	for (size_t index = 0; index < reaches.size(); ++index)
	{
		forEachTile(reaches[index], [&](size_t in_tile)
		{
			lists[lists[in_tile]++] = static_cast<uint32_t>(index);
		});
	}

	std::copy_backward(lists.begin(), lists.begin() + shader::instanceTileCount, lists.begin() + shader::instanceTileCount + 1);
	lists[0] = static_cast<uint32_t>(shader::instanceTileCount) + 1;

	out_scene.sunTileX = Vec4(sunX * sunScale.x, -sunMin.x * sunScale.x);
	out_scene.sunTileY = Vec4(sunY * sunScale.y, -sunMin.y * sunScale.y);

	if (instances.empty())
	{
		out_scene.sunTileX = Vec4(0.0f);
		out_scene.sunTileY = Vec4(0.0f);
	}
}

// The place in the sorted instances of the one whose outline shows through what hides it, or negative
int FindInstanceShowingThrough(const GpuResources& in_gpu)
{
	for (size_t index = 0; index < in_gpu.sortedInstances.size(); ++index)
	{
		if (in_gpu.sortedInstances[index].showsThrough)
		{
			return static_cast<int>(index);
		}
	}

	return -1;
}

// The world block that all the resident terrain is below, or nothing if there is none
std::optional<int> FindTerrainTop(const GpuResources& in_gpu)
{
	std::optional<int> top;

	for (size_t slot = 0; slot < in_gpu.chunkTops.size(); ++slot)
	{
		if (in_gpu.chunkTops[slot] == 0)
		{
			continue;
		}

		// The chunk of the resident area that the slot holds
		const int slotY = static_cast<int>(slot / terrainSlots.x) % terrainSlots.y;
		const int chunkY = in_gpu.terrainMin.y + WrapSlot(slotY - in_gpu.terrainMin.y, terrainSlots.y);

		top = std::max(top.value_or(std::numeric_limits<int>::lowest()), chunkY * world::chunkBlocks + in_gpu.chunkTops[slot]);
	}

	return top;
}

// The instances and the lists of them. Nothing can be drawn without both
[[nodiscard]] bool UploadInstances(GpuResources& inout_gpu, SDL_GPUCommandBuffer* in_commandBuffer)
{
	SDL_GPUDevice* const gpuDevice = inout_gpu.device.Get();
	const size_t instanceBytes = inout_gpu.sortedInstances.size() * sizeof(shader::InstanceData);
	const size_t listBytes = inout_gpu.tileLists.size() * sizeof(uint32_t);

	if (instanceBytes > 0)
	{
		void* const mapped = MapFrameBuffer(gpuDevice, inout_gpu.instances, instanceBytes);

		if (mapped == nullptr)
		{
			return false;
		}

		shader::InstanceData* next = static_cast<shader::InstanceData*>(mapped);

		for (const SortedInstance& instance : inout_gpu.sortedInstances)
		{
			*next++ = instance.data;
		}

		UploadFrameBuffer(gpuDevice, in_commandBuffer, inout_gpu.instances, instanceBytes);
	}

	void* const mapped = MapFrameBuffer(gpuDevice, inout_gpu.instanceTiles, listBytes);

	if (mapped == nullptr)
	{
		return false;
	}

	std::memcpy(mapped, inout_gpu.tileLists.data(), listBytes);
	UploadFrameBuffer(gpuDevice, in_commandBuffer, inout_gpu.instanceTiles, listBytes);

	return true;
}

// Sends some slices of a volume through a transfer buffer that is kept. The rest of the volume stays as it is
[[nodiscard]] bool UploadSlices(SDL_GPUDevice* in_gpuDevice, SDL_GPUCopyPass* in_copyPass, SDL_GPUTransferBuffer* in_transfer, SDL_GPUTexture* in_texture, const void* in_data, size_t in_bytes, int in_firstSlice, const IVec3& in_size)
{
	void* const mapped = SDL_MapGPUTransferBuffer(in_gpuDevice, in_transfer, true);

	if (mapped == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to map a transfer buffer for the cutaway: {}", SDL_GetError());
		return false;
	}

	std::memcpy(mapped, in_data, in_bytes);
	SDL_UnmapGPUTransferBuffer(in_gpuDevice, in_transfer);

	SDL_GPUTextureTransferInfo source{};
	source.transfer_buffer = in_transfer;

	SDL_GPUTextureRegion destination{};
	destination.texture = in_texture;
	destination.z = static_cast<Uint32>(in_firstSlice);
	destination.w = static_cast<Uint32>(in_size.x);
	destination.h = static_cast<Uint32>(in_size.y);
	destination.d = static_cast<Uint32>(in_size.z);

	SDL_UploadToGPUTexture(in_copyPass, &source, &destination, false);

	return true;
}

// Whichever of the two maps have changed since they were last uploaded
[[nodiscard]] bool UploadCutaway(GpuResources& inout_gpu, SDL_GPUCommandBuffer* in_commandBuffer, const CutawayView& in_view)
{
	SDL_GPUDevice* const gpuDevice = inout_gpu.device.Get();
	bool succeeded = true;

	for (size_t slot = 0; slot < in_view.maps.size(); ++slot)
	{
		const CutawayMap* const map = in_view.maps[slot];

		if (map == nullptr || map->lights.empty() || map->revision == inout_gpu.cutawayRevisions[slot])
		{
			continue;
		}

		SOLAR_ASSERT(map->columns.size() * sizeof(uint32_t) == cutawayMapBytes && map->lights.size() == roomLightBytes, "A cutaway map has {} columns and {} lights", map->columns.size(), map->lights.size());

		const int place = static_cast<int>(slot);
		SDL_GPUCopyPass* const copyPass = SDL_BeginGPUCopyPass(in_commandBuffer);

		const bool isSent =
			UploadSlices(gpuDevice, copyPass, inout_gpu.cutawayTransfer.Get(), inout_gpu.cutawayTexture.Get(), map->columns.data(), cutawayMapBytes, place * shader::cutawayLayers, { shader::cutawaySize, shader::cutawaySize, shader::cutawayLayers }) &&
			UploadSlices(gpuDevice, copyPass, inout_gpu.roomLightTransfer.Get(), inout_gpu.roomLightTexture.Get(), map->lights.data(), roomLightBytes, place * shader::cutawaySize, { shader::roomLightHeight, shader::cutawaySize, shader::cutawaySize });

		SDL_EndGPUCopyPass(copyPass);

		inout_gpu.cutawayRevisions[slot] = isSent ? map->revision : inout_gpu.cutawayRevisions[slot];
		succeeded = succeeded && isSent;
	}

	return succeeded;
}

GpuHandle<SDL_GPUShader> LoadShader(SDL_GPUDevice* in_gpuDevice, const char* in_path, SDL_GPUShaderStage in_shaderStage, Uint32 in_numUniformBuffers, Uint32 in_numStorageTextures, Uint32 in_numSamplers, Uint32 in_numStorageBuffers)
{
	filesystem::Buffer buffer;

	if (filesystem::ReadFile(in_path, buffer) != Error::NONE)
	{
		SOLAR_LOG_ERR(
			RENDER,
			"Failed to load shader file \"{}\": {}", in_path, SDL_GetError()
		);
		return {};
	}

	SDL_GPUShaderCreateInfo info{};
	info.code = buffer.data;
	info.code_size = buffer.bytes;
	info.entrypoint = "main"; // matches -E main
	info.format = SDL_GPU_SHADERFORMAT_SPIRV;
	info.stage = in_shaderStage;
	info.num_samplers = in_numSamplers;
	info.num_uniform_buffers = in_numUniformBuffers;
	info.num_storage_textures = in_numStorageTextures;
	info.num_storage_buffers = in_numStorageBuffers;

	GpuHandle<SDL_GPUShader> gpuShader(in_gpuDevice, SDL_CreateGPUShader(in_gpuDevice, &info));
	if (gpuShader.Get() == nullptr)
	{
		SOLAR_LOG_ERR(
			RENDER,
			"Failed to create GPU shader: {}", SDL_GetError()
		);
		return {};
	}

	return gpuShader;
}

// One pass over the resident terrain, which reads that many storage textures and storage buffers and writes a storage texture
GpuHandle<SDL_GPUComputePipeline> LoadTerrainPipeline(SDL_GPUDevice* in_gpuDevice, const char* in_path, Uint32 in_texturesRead, Uint32 in_buffersRead)
{
	filesystem::Buffer buffer;

	if (filesystem::ReadFile(in_path, buffer) != Error::NONE)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to load shader file \"{}\": {}", in_path, SDL_GetError());
		return {};
	}

	SDL_GPUComputePipelineCreateInfo info{};
	info.code = buffer.data;
	info.code_size = buffer.bytes;
	info.entrypoint = "main";
	info.format = SDL_GPU_SHADERFORMAT_SPIRV;
	info.num_readonly_storage_textures = in_texturesRead;
	info.num_readonly_storage_buffers = in_buffersRead;
	info.num_readwrite_storage_textures = 1;
	info.num_uniform_buffers = 1;
	info.threadcount_x = terrainGroupSize;
	info.threadcount_y = terrainGroupSize;
	info.threadcount_z = terrainGroupSize;

	GpuHandle<SDL_GPUComputePipeline> pipeline(in_gpuDevice, SDL_CreateGPUComputePipeline(in_gpuDevice, &info));

	if (pipeline.Get() == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to create the compute pipeline in \"{}\": {}", in_path, SDL_GetError());
	}

	return pipeline;
}

// A box of the resident terrain, in blocks from its corner, up to but not including the high one
struct TerrainBox
{
	IVec3 low = { terrainBlocksX, terrainBlocksY, terrainBlocksZ };
	IVec3 high = { 0, 0, 0 };

	bool IsEmpty() const
	{
		return glm::any(glm::greaterThanEqual(low, high));
	}

	void Add(const IVec3& in_low, const IVec3& in_high)
	{
		low = glm::min(low, in_low);
		high = glm::max(high, in_high);
	}

	// The part of it that is resident
	TerrainBox Clamped() const
	{
		return { glm::max(low, IVec3(0)), glm::min(high, IVec3(terrainBlocksX, terrainBlocksY, terrainBlocksZ)) };
	}
};

// Joins boxes that fit together into a larger one, for as long as any two do. Whatever has to be done some way around each
// is then done once rather than again for every neighbour
void JoinBoxes(std::vector<TerrainBox>& inout_boxes)
{
	const auto volumeOf = [](const TerrainBox& in_box)
	{
		const IVec3 size = in_box.high - in_box.low;
		return size.x * size.y * size.z;
	};

	for (size_t index = 0; index < inout_boxes.size();)
	{
		TerrainBox& box = inout_boxes[index];
		bool hasGrown = false;

		for (size_t other = index + 1; other < inout_boxes.size(); ++other)
		{
			TerrainBox both = box;
			both.Add(inout_boxes[other].low, inout_boxes[other].high);

			// Only when there is nothing in it that was in neither
			if (volumeOf(both) == volumeOf(box) + volumeOf(inout_boxes[other]))
			{
				box = both;
				inout_boxes[other] = inout_boxes.back();
				inout_boxes.pop_back();
				hasGrown = true;
				break;
			}
		}

		if (hasGrown)
		{
			// One that did not fit an earlier box may do now
			index = 0;
		}
		else
		{
			++index;
		}
	}
}

shader::TerrainPassConstants MakeTerrainPass(const GpuResources& in_gpu)
{
	shader::TerrainPassConstants data{};
	data.residentMin = shader::int4(in_gpu.terrainMin * world::chunkBlocks, 0);

	return data;
}

// Runs one pass over a box, which reads one of the two or neither
void DispatchTerrainPass(
	SDL_GPUCommandBuffer* in_commandBuffer,
	SDL_GPUComputePipeline* in_pipeline,
	SDL_GPUTexture* in_readTexture,
	SDL_GPUBuffer* in_readBuffer,
	SDL_GPUTexture* in_write,
	const TerrainBox& in_box,
	shader::TerrainPassConstants& inout_data
)
{
	const TerrainBox box = in_box.Clamped();

	if (box.IsEmpty())
	{
		return;
	}

	const IVec3 size = box.high - box.low;
	const IVec3 groups = (size + terrainGroupSize - 1) / terrainGroupSize;

	inout_data.dispatchMin = shader::int4(box.low, 0);
	inout_data.dispatchSize = shader::int4(size, 0);

	SDL_GPUStorageTextureReadWriteBinding written{};
	written.texture = in_write;

	SDL_GPUComputePass* const pass = SDL_BeginGPUComputePass(in_commandBuffer, &written, 1, nullptr, 0);

	SDL_BindGPUComputePipeline(pass, in_pipeline);

	if (in_readTexture != nullptr)
	{
		SDL_BindGPUComputeStorageTextures(pass, 0, &in_readTexture, 1);
	}

	if (in_readBuffer != nullptr)
	{
		SDL_BindGPUComputeStorageBuffers(pass, 0, &in_readBuffer, 1);
	}

	SDL_PushGPUComputeUniformData(in_commandBuffer, 0, &inout_data, sizeof(inout_data));
	SDL_DispatchGPUCompute(pass, static_cast<Uint32>(groups.x), static_cast<Uint32>(groups.y), static_cast<Uint32>(groups.z));
	SDL_EndGPUComputePass(pass);
}

// Writes how far the blocks of some boxes have faded into them. Boxes that are whole as they are need nothing where
// nothing fades
[[nodiscard]] bool FadeTerrain(GpuResources& inout_gpu, SDL_GPUCommandBuffer* in_commandBuffer, const std::vector<TerrainBox>& in_boxes, bool in_areWhole)
{
	struct Part
	{
		TerrainBox box;
		shader::int4 fadeMin;
		shader::int4 fadeSize;
	};

	const BlockFades& fades = inout_gpu.fades;

	if (in_areWhole && fades.IsWhole())
	{
		return true;
	}

	// What can fade, up to the top of the terrain
	const IVec3 corner = IVec3(fades.minBlock - glm::i64vec3(inout_gpu.terrainMin * world::chunkBlocks));
	const IVec3 end = { corner.x + BlockFades::width, terrainBlocksY, corner.z + BlockFades::width };

	std::vector<Part> parts;
	int used = 0;

	for (const TerrainBox& whole : in_boxes)
	{
		const TerrainBox box = whole.Clamped();
		const TerrainBox fading = { glm::max(box.low, corner), glm::min(box.high, end) };

		if (box.IsEmpty() || (in_areWhole && fading.IsEmpty()))
		{
			continue;
		}

		if (fading.IsEmpty())
		{
			parts.push_back({ box, shader::int4(0), shader::int4(0) });
			continue;
		}

		const int low = glm::min(fading.low.y - corner.y, BlockFades::height - 1);
		const int high = glm::clamp(fading.high.y - corner.y, low + 1, BlockFades::height);
		const IVec3 size = { fading.high.x - fading.low.x, high - low, fading.high.z - fading.low.z };
		const int stride = (size.y + 3) / 4;

		parts.push_back({ box, shader::int4(fading.low.x, corner.y + low, fading.low.z, used), shader::int4(size, stride) });
		used += size.x * size.z * stride;
	}

	if (parts.empty())
	{
		return true;
	}

	// There is always something to bind
	const size_t bytes = static_cast<size_t>(std::max(used, 1)) * sizeof(uint32_t);
	SDL_GPUDevice* const gpuDevice = inout_gpu.device.Get();
	uint8_t* const mapped = bytes <= fadeBytes ? static_cast<uint8_t*>(SDL_MapGPUTransferBuffer(gpuDevice, inout_gpu.fadeTransfer.Get(), true)) : nullptr;

	if (mapped == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to send how far {} bytes of terrain have faded: {}", bytes, SDL_GetError());
		return false;
	}

	for (const Part& part : parts)
	{
		uint8_t* to = mapped + static_cast<size_t>(part.fadeMin.w) * sizeof(uint32_t);

		for (int z = 0; z < part.fadeSize.z; ++z)
		{
			for (int x = 0; x < part.fadeSize.x; ++x)
			{
				const IVec3 place = IVec3(part.fadeMin) - corner + IVec3(x, 0, z);
				const size_t from = static_cast<size_t>((place.z * BlockFades::width + place.x) * BlockFades::height + place.y);

				std::memcpy(to, fades.values.data() + from, static_cast<size_t>(part.fadeSize.y));
				to += static_cast<size_t>(part.fadeSize.w) * sizeof(uint32_t);
			}
		}
	}

	SDL_UnmapGPUTransferBuffer(gpuDevice, inout_gpu.fadeTransfer.Get());

	SDL_GPUTransferBufferLocation source{};
	source.transfer_buffer = inout_gpu.fadeTransfer.Get();

	SDL_GPUBufferRegion destination{};
	destination.buffer = inout_gpu.fadeBuffer.Get();
	destination.size = static_cast<Uint32>(bytes);

	SDL_GPUCopyPass* const copyPass = SDL_BeginGPUCopyPass(in_commandBuffer);
	SDL_UploadToGPUBuffer(copyPass, &source, &destination, true);
	SDL_EndGPUCopyPass(copyPass);

	for (const Part& part : parts)
	{
		shader::TerrainPassConstants data = MakeTerrainPass(inout_gpu);
		data.fadeMin = part.fadeMin;
		data.fadeSize = part.fadeSize;

		DispatchTerrainPass(in_commandBuffer, inout_gpu.fadePipeline.Get(), nullptr, inout_gpu.fadeBuffer.Get(), inout_gpu.terrainBlockTexture.Get(), part.box, data);
	}

	return true;
}

// Draws the block the player holds in the middle of the bottom of the window.
void DrawHeldBlock(
	const GpuResources& in_gpu,
	SDL_GPUCommandBuffer* in_commandBuffer,
	SDL_GPURenderPass* in_pass,
	world::BlockEntry in_block,
	IVec2 in_windowPixels
)
{
	constexpr float SHARE_OF_HEIGHT = 0.1f;
	constexpr float MARGIN = 0.02f;

	const world::BlockType type = world::BlockTypeOf(in_block);
	const float height = static_cast<float>(in_windowPixels.y);
	const float size = std::floor(height * SHARE_OF_HEIGHT);

	if (type == world::airBlock || type.value >= in_gpu.blockLooks.size() || size < 1.0f)
	{
		return;
	}

	const BlockLook& look = in_gpu.blockLooks[type.value];

	if (look.variantCount <= 0)
	{
		return;
	}

	SDL_GPUViewport viewport{};
	viewport.x = std::floor((static_cast<float>(in_windowPixels.x) - size) * 0.5f);
	viewport.y = std::floor(height * (1.0f - MARGIN) - size);
	viewport.w = size;
	viewport.h = size;
	viewport.max_depth = 1.0f;

	// Only the four turns about the vertical are drawn, as in the scene.
	const int turns = look.hasRandomTurn ? 0 : static_cast<int>(world::BlockOrientationOf(in_block) & 3u);

	// One that has aged at two opposite corners, as then both what has and what has not are seen
	constexpr int someCorners = 0b00101100;
	const int pattern = look.firstPattern + (look.aged > 0.0f ? AgedPattern(someCorners, 0) : 0);
	const shader::HeldBlockConstants data = { .pattern = { pattern, turns, 0, 0 } };

	SDL_GPUTexture* const patterns = in_gpu.patterns.texture.Get();
	SDL_GPUBuffer* const colors = in_gpu.patterns.colors.Get();

	SDL_SetGPUViewport(in_pass, &viewport);
	SDL_BindGPUGraphicsPipeline(in_pass, in_gpu.heldBlockPipeline.Get());
	SDL_BindGPUFragmentStorageTextures(in_pass, 0, &patterns, 1);
	SDL_BindGPUFragmentStorageBuffers(in_pass, 0, &colors, 1);
	SDL_PushGPUFragmentUniformData(in_commandBuffer, 0, &data, sizeof(data));
	SDL_DrawGPUPrimitives(in_pass, 3, 1, 0, 0);
}

// Writes the same entry into every block of some boxes of whole chunks
[[nodiscard]] Error FillTerrain(GpuResources& inout_gpu, const std::vector<TerrainBox>& in_boxes, uint32_t in_entry)
{
	SDL_GPUCommandBuffer* const commandBuffer = SDL_AcquireGPUCommandBuffer(inout_gpu.device.Get());

	if (commandBuffer == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to acquire a command buffer for terrain: {}", SDL_GetError());
		return Error::RENDERER_FAILURE;
	}

	shader::TerrainPassConstants data = MakeTerrainPass(inout_gpu);
	data.fill.x = static_cast<int>(in_entry);
	++inout_gpu.terrainRevision;

	for (const TerrainBox& box : in_boxes)
	{
		DispatchTerrainPass(commandBuffer, inout_gpu.fillPipeline.Get(), nullptr, nullptr, inout_gpu.terrainBlockTexture.Get(), box, data);

		// Nothing solid is left in any of them
		for (int z = box.low.z; z < box.high.z; z += world::chunkBlocks)
		{
			for (int y = box.low.y; y < box.high.y; y += world::chunkBlocks)
			{
				for (int x = box.low.x; x < box.high.x; x += world::chunkBlocks)
				{
					const IVec3 chunk = inout_gpu.terrainMin + IVec3(x, y, z) / world::chunkBlocks;
					const IVec3 slot(WrapSlot(chunk.x, terrainSlots.x), WrapSlot(chunk.y, terrainSlots.y), WrapSlot(chunk.z, terrainSlots.z));
					inout_gpu.chunkTops[static_cast<size_t>((slot.z * terrainSlots.y + slot.y) * terrainSlots.x + slot.x)] = 0;
				}
			}
		}
	}

	SDL_SubmitGPUCommandBuffer(commandBuffer);

	return Error::NONE;
}

// Works out the distances again in a box, and in_reach further each way
void FindTerrainDistances(GpuResources& inout_gpu, SDL_GPUCommandBuffer* in_commandBuffer, const TerrainBox& in_box, int in_reach)
{
	++inout_gpu.terrainRevision;

	const TerrainBox whole = in_box.Clamped();
	const IVec3 limitYZ(0, blockDistanceLimit, blockDistanceLimit);
	const IVec3 limitZ(0, 0, blockDistanceLimit);

	// The last pass also looks at the blocks touching each one, so the others go a block further
	const IVec3 touching(1, 1, 0);

	shader::TerrainPassConstants data = MakeTerrainPass(inout_gpu);

	SDL_GPUTexture* const blocks = inout_gpu.terrainBlockTexture.Get();
	SDL_GPUTexture* const first = inout_gpu.distanceScratch[0].Get();
	SDL_GPUTexture* const second = inout_gpu.distanceScratch[1].Get();

	// No more at once than the scratch volumes have room for
	for (int z = whole.low.z; z < whole.high.z; z += distanceBoxSize)
	{
		for (int y = whole.low.y; y < whole.high.y; y += distanceBoxSize)
		{
			for (int x = whole.low.x; x < whole.high.x; x += distanceBoxSize)
			{
				const IVec3 low = IVec3(x, y, z) - in_reach;
				const IVec3 high = glm::min(IVec3(x, y, z) + distanceBoxSize, whole.high) + in_reach;

				data.scratchMin = shader::int4(IVec3(x, y, z) - 2 * blockDistanceLimit - 1, 0);

				// The z pass writes the box, the y pass covers the limit further along z for it to read, and the x pass the
				// limit further along y and z
				DispatchTerrainPass(in_commandBuffer, inout_gpu.distancePipelines[0].Get(), blocks, nullptr, first, { low - limitYZ - touching, high + limitYZ + touching }, data);
				DispatchTerrainPass(in_commandBuffer, inout_gpu.distancePipelines[1].Get(), first, nullptr, second, { low - limitZ - touching, high + limitZ + touching }, data);
				DispatchTerrainPass(in_commandBuffer, inout_gpu.distancePipelines[2].Get(), second, nullptr, blocks, { low, high }, data);
			}
		}
	}
}

// Fades the terrain as it is told to, wherever that is not how it is
[[nodiscard]] bool UpdateFades(GpuResources& inout_gpu, SDL_GPUCommandBuffer* in_commandBuffer, const BlockFades* in_fades, int in_terrainTop)
{
	constexpr size_t rowBytes = BlockFades::height;
	static constexpr std::array<uint8_t, BlockFades::height> whole{};

	const uint64_t revision = in_fades != nullptr ? in_fades->revision : 0;

	if (revision == inout_gpu.fades.revision)
	{
		return true;
	}

	SOLAR_ASSERT(in_fades == nullptr || in_fades->values.size() == BlockFades::columnCount * rowBytes, "There are fades for {} blocks", in_fades->values.size());

	std::swap(inout_gpu.fades, inout_gpu.lastFades);

	const BlockFades& last = inout_gpu.lastFades;
	BlockFades& now = inout_gpu.fades;

	// Both are whole outside their boxes, so nothing else has to be written or compared
	for (int z = now.low.y; z < now.high.y; ++z)
	{
		std::fill_n(now.values.begin() + static_cast<std::ptrdiff_t>(BlockFades::RowOf(now.low.x, z)), static_cast<size_t>(now.high.x - now.low.x) * rowBytes, BlockFades::whole);
	}

	now.minBlock = in_fades != nullptr ? in_fades->minBlock : last.minBlock;
	now.low = in_fades != nullptr ? in_fades->low : IVec2(0);
	now.high = in_fades != nullptr ? in_fades->high : IVec2(0);
	now.revision = revision;

	for (int z = now.low.y; z < now.high.y; ++z)
	{
		const std::ptrdiff_t row = static_cast<std::ptrdiff_t>(BlockFades::RowOf(now.low.x, z));
		std::copy_n(in_fades->values.begin() + row, static_cast<size_t>(now.high.x - now.low.x) * rowBytes, now.values.begin() + row);
	}

	const auto rowOf = [&](const BlockFades& in_from, int64_t in_x, int64_t in_z)
	{
		const int64_t x = in_x - in_from.minBlock.x;
		const int64_t z = in_z - in_from.minBlock.z;
		const bool isInside = x >= 0 && z >= 0 && x < BlockFades::width && z < BlockFades::width;

		return isInside ? in_from.values.data() + BlockFades::RowOf(static_cast<int>(x), static_cast<int>(z)) : whole.data();
	};

	const glm::i64vec3 corner = glm::i64vec3(inout_gpu.terrainMin) * static_cast<int64_t>(world::chunkBlocks);
	TerrainBox changed;
	TerrainBox cleared;

	// By where they are in the world, over everything that has faded in either
	const auto compare = [&](const BlockFades& in_over)
	{
		for (int64_t z = in_over.minBlock.z + in_over.low.y; z < in_over.minBlock.z + in_over.high.y; ++z)
		{
			for (int64_t x = in_over.minBlock.x + in_over.low.x; x < in_over.minBlock.x + in_over.high.x; ++x)
			{
				const uint8_t* const before = rowOf(last, x, z);
				const uint8_t* const after = rowOf(now, x, z);
				const bool isLevel = last.minBlock.y == now.minBlock.y;

				if ((isLevel && std::memcmp(before, after, rowBytes) == 0) || (std::memcmp(before, whole.data(), rowBytes) == 0 && std::memcmp(after, whole.data(), rowBytes) == 0))
				{
					continue;
				}

				const auto valueAt = [](const uint8_t* in_row, int64_t in_up)
				{
					return in_up < 0 ? BlockFades::whole : in_row[std::min<int64_t>(in_up, BlockFades::height - 1)];
				};

				const int64_t low = std::min(last.minBlock.y, now.minBlock.y);
				const int64_t high = std::max(last.minBlock.y, now.minBlock.y) + BlockFades::height;

				for (int64_t y = low; y < high; ++y)
				{
					const uint8_t was = valueAt(before, y - last.minBlock.y);
					const uint8_t is = valueAt(after, y - now.minBlock.y);

					if (was == is)
					{
						continue;
					}

					// The last of them stands for everything over it
					const IVec3 block = IVec3(glm::i64vec3(x, y, z) - corner);
					const IVec3 end = { block.x + 1, y == high - 1 ? std::max(in_terrainTop - static_cast<int>(corner.y), block.y + 1) : block.y + 1, block.z + 1 };

					changed.Add(block, end);

					if ((was == BlockFades::clear) != (is == BlockFades::clear))
					{
						cleared.Add(block, end);
					}
				}
			}
		}
	};

	compare(now);

	if (last.minBlock != now.minBlock || last.low != now.low || last.high != now.high)
	{
		compare(last);
	}

	if (changed.IsEmpty())
	{
		return true;
	}

	if (FadeTerrain(inout_gpu, in_commandBuffer, { changed }, false) == false)
	{
		return false;
	}

	if (cleared.IsEmpty() == false)
	{
		FindTerrainDistances(inout_gpu, in_commandBuffer, cleared, blockDistanceLimit);
	}

	return true;
}

// The terrain volumes are a fixed size, so they are made once and start as all air. A texture
// starts out holding whatever was in memory, and a slot no chunk has been sent to is still read
// by the ambient occlusion probes, so every texel is written. Block types start as one pattern's
// worth of placeholders, so the shader always has something to bind
[[nodiscard]] bool CreateTerrainVolumes(GpuResources& inout_gpu)
{
	SDL_GPUDevice* const gpuDevice = inout_gpu.device.Get();

	// The scene reads the blocks, and the distance passes read and write them
	constexpr SDL_GPUTextureUsageFlags blockUsage = SDL_GPU_TEXTUREUSAGE_GRAPHICS_STORAGE_READ | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
	constexpr SDL_GPUTextureUsageFlags scratchUsage = SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;

	if (SDL_GPUTextureSupportsFormat(gpuDevice, SDL_GPU_TEXTUREFORMAT_R32_UINT, SDL_GPU_TEXTURETYPE_3D, blockUsage) == false)
	{
		SOLAR_LOG_ERR(RENDER, "The GPU cannot read and write a 3D R32_UINT texture from shaders, which the terrain needs");
		return false;
	}

	const IVec3 blockSize = terrainSlots * world::chunkBlocks;

	inout_gpu.terrainBlockTexture = GpuHandle<SDL_GPUTexture>(gpuDevice, CreateVoxelTexture(gpuDevice, blockSize, SDL_GPU_TEXTUREFORMAT_R32_UINT, blockUsage));

	for (GpuHandle<SDL_GPUTexture>& scratch : inout_gpu.distanceScratch)
	{
		scratch = GpuHandle<SDL_GPUTexture>(gpuDevice, CreateVoxelTexture(gpuDevice, IVec3(distanceScratchSize), SDL_GPU_TEXTUREFORMAT_R32_UINT, scratchUsage));

		if (scratch.Get() == nullptr)
		{
			SOLAR_LOG_ERR(RENDER, "Failed to create the terrain distance volumes: {}", SDL_GetError());
			return false;
		}
	}

	inout_gpu.distancePipelines[0] = LoadTerrainPipeline(gpuDevice, "shaders/TerrainDistanceX.comp.spv", 1, 0);
	inout_gpu.distancePipelines[1] = LoadTerrainPipeline(gpuDevice, "shaders/TerrainDistanceY.comp.spv", 1, 0);
	inout_gpu.distancePipelines[2] = LoadTerrainPipeline(gpuDevice, "shaders/TerrainDistanceZ.comp.spv", 1, 0);
	inout_gpu.fadePipeline = LoadTerrainPipeline(gpuDevice, "shaders/TerrainFade.comp.spv", 0, 1);
	inout_gpu.fillPipeline = LoadTerrainPipeline(gpuDevice, "shaders/TerrainFill.comp.spv", 0, 0);

	if (inout_gpu.distancePipelines[0].Get() == nullptr || inout_gpu.distancePipelines[1].Get() == nullptr || inout_gpu.distancePipelines[2].Get() == nullptr || inout_gpu.fadePipeline.Get() == nullptr || inout_gpu.fillPipeline.Get() == nullptr)
	{
		return false;
	}

	inout_gpu.patterns.texture = GpuHandle<SDL_GPUTexture>(gpuDevice, CreateVoxelTexture(gpuDevice, IVec3(world::blockVoxels)));
	inout_gpu.patterns.colors = CreateStorageBuffer(gpuDevice, sizeof(Vec4) * shader::patternColours);

	if (inout_gpu.terrainBlockTexture.Get() == nullptr || inout_gpu.patterns.texture.Get() == nullptr || inout_gpu.patterns.colors.Get() == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to create the terrain volumes: {}", SDL_GetError());
		return false;
	}

	SDL_GPUTransferBufferCreateInfo fadeInfo{};
	fadeInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
	fadeInfo.size = static_cast<Uint32>(fadeBytes);

	inout_gpu.fadeBuffer = CreateStorageBuffer(gpuDevice, fadeBytes, SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ);
	inout_gpu.fadeTransfer = GpuHandle<SDL_GPUTransferBuffer>(gpuDevice, SDL_CreateGPUTransferBuffer(gpuDevice, &fadeInfo));

	if (inout_gpu.fadeBuffer.Get() == nullptr || inout_gpu.fadeTransfer.Get() == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to create the buffer for what has faded: {}", SDL_GetError());
		return false;
	}

	// Made now, so that the first building to open does not have to wait for them
	inout_gpu.fades.values.assign(BlockFades::columnCount * BlockFades::height, BlockFades::whole);
	inout_gpu.lastFades.values.assign(BlockFades::columnCount * BlockFades::height, BlockFades::whole);

	SDL_GPUTransferBufferCreateInfo cutawayInfo{};
	cutawayInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
	cutawayInfo.size = static_cast<Uint32>(cutawayMapBytes);

	const IVec3 cutawayVolume(shader::cutawaySize, shader::cutawaySize, 2 * shader::cutawayLayers);

	inout_gpu.cutawayTexture = GpuHandle<SDL_GPUTexture>(gpuDevice, CreateVoxelTexture(gpuDevice, cutawayVolume, SDL_GPU_TEXTUREFORMAT_R32_UINT));
	inout_gpu.cutawayTransfer = GpuHandle<SDL_GPUTransferBuffer>(gpuDevice, SDL_CreateGPUTransferBuffer(gpuDevice, &cutawayInfo));

	SDL_GPUTransferBufferCreateInfo lightInfo = cutawayInfo;
	lightInfo.size = static_cast<Uint32>(roomLightBytes);

	const IVec3 lightVolume(shader::roomLightHeight, shader::cutawaySize, 2 * shader::cutawaySize);

	inout_gpu.roomLightTexture = GpuHandle<SDL_GPUTexture>(gpuDevice, CreateVoxelTexture(gpuDevice, lightVolume));
	inout_gpu.roomLightTransfer = GpuHandle<SDL_GPUTransferBuffer>(gpuDevice, SDL_CreateGPUTransferBuffer(gpuDevice, &lightInfo));

	if (inout_gpu.cutawayTexture.Get() == nullptr || inout_gpu.cutawayTransfer.Get() == nullptr || inout_gpu.roomLightTexture.Get() == nullptr || inout_gpu.roomLightTransfer.Get() == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to create the cutaway volumes: {}", SDL_GetError());
		return false;
	}

	inout_gpu.chunkTops.assign(static_cast<size_t>(terrainSlots.x) * terrainSlots.y * terrainSlots.z, 0);
	inout_gpu.patterns.count = 0;

	SDL_GPUCommandBuffer* commandBuffer = SDL_AcquireGPUCommandBuffer(gpuDevice);

	if (commandBuffer == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to acquire a command buffer to clear the terrain: {}", SDL_GetError());
		return false;
	}

	// One chunk of air, copied into every slot
	const std::vector<uint32_t> air(world::chunkBlockCount, openAir);
	const std::vector<uint8_t> emptyPattern(static_cast<size_t>(world::blockVoxels) * world::blockVoxels * world::blockVoxels, 0);
	const std::array<Vec4, shader::patternColours> noColours{};

	GpuHandle<SDL_GPUTransferBuffer> airTransfer = StageBytes(gpuDevice, air.data(), air.size() * sizeof(uint32_t));
	std::vector<GpuHandle<SDL_GPUTransferBuffer>> transfers;

	SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(commandBuffer);

	bool succeeded = airTransfer.Get() != nullptr;

	for (int z = 0; z < terrainSlots.z && succeeded; ++z)
	{
		for (int y = 0; y < terrainSlots.y; ++y)
		{
			for (int x = 0; x < terrainSlots.x; ++x)
			{
				SDL_GPUTextureTransferInfo source{};
				source.transfer_buffer = airTransfer.Get();

				SDL_GPUTextureRegion destination{};
				destination.texture = inout_gpu.terrainBlockTexture.Get();
				destination.x = static_cast<Uint32>(x * world::chunkBlocks);
				destination.y = static_cast<Uint32>(y * world::chunkBlocks);
				destination.z = static_cast<Uint32>(z * world::chunkBlocks);
				destination.w = world::chunkBlocks;
				destination.h = world::chunkBlocks;
				destination.d = world::chunkBlocks;

				SDL_UploadToGPUTexture(copyPass, &source, &destination, false);
			}
		}
	}

	if (succeeded)
	{
		transfers.push_back(UploadRegion(gpuDevice, copyPass, inout_gpu.patterns.texture.Get(), emptyPattern.data(), emptyPattern.size(), IVec3(0), IVec3(world::blockVoxels)));
		transfers.push_back(UploadBuffer(gpuDevice, copyPass, inout_gpu.patterns.colors.Get(), noColours.data(), sizeof(noColours)));

		for (const GpuHandle<SDL_GPUTransferBuffer>& transfer : transfers)
		{
			succeeded = succeeded && transfer.Get() != nullptr;
		}
	}

	SDL_EndGPUCopyPass(copyPass);
	SDL_SubmitGPUCommandBuffer(commandBuffer);

	if (succeeded == false)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to clear the terrain volumes");
	}

	return succeeded;
}
}

// Defined here rather than in the header, where GpuResources is incomplete
Renderer::Renderer() = default;
Renderer::~Renderer() = default;

Error Renderer::Initialize(Window& in_window, DebugUiCallback in_debugUiCallback)
{
	SDL_Window* const sdlWindow = in_window.GetHandle();
	debugUiCallback = in_debugUiCallback;

	gpu = std::make_unique<GpuResources>();

	if (enableGpuDebug)
	{
		// Said of every 3D texture, about how SDL prepares them, and harmless. It buries the warnings that matter
		SDL_setenv_unsafe("VK_LAYER_MESSAGE_ID_FILTER", "0x9b0d5645", 0);
	}

	// TODO: advertise DXIL and MSL once the shader toolchain produces them.
	// Only offering SPIR-V means SDL will always select Vulkan, including on
	// Windows where D3D12 would be the better default.
	if (gpu->device.Create(SDL_GPU_SHADERFORMAT_SPIRV, enableGpuDebug) == false)
	{
		SOLAR_LOG_ERR(
			RENDER,
			"Failed to create GPU device: {}", SDL_GetError()
		);
		return Error::RENDERER_FAILURE;
	}

	SDL_GPUDevice* const gpuDevice = gpu->device.Get();

	// Checked up front rather than discovered as a null texture later. Every Vulkan
	// implementation we care about supports this, so a failure here means something is very
	// wrong and is worth saying so plainly
	if (SDL_GPUTextureSupportsFormat(
			gpuDevice,
			sceneFormat,
			SDL_GPU_TEXTURETYPE_2D,
			SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER
		) == false)
	{
		SOLAR_LOG_ERR(
			RENDER,
			"The GPU cannot use the HDR scene format as a colour target and sampler"
		);
		return Error::RENDERER_FAILURE;
	}

	if (gpu->device.ClaimWindow(sdlWindow) == false)
	{
		SOLAR_LOG_ERR(
			RENDER,
			"Failed to claim window for GPU device: {}", SDL_GetError()
		);
		return Error::RENDERER_FAILURE;
	}

	SDL_GPUPresentMode presentMode = PickPresentMode(gpuDevice, sdlWindow);

	// clang-format off
		SOLAR_LOG_INFO(
			RENDER,
			"Drawing with {}, showing frames with {}",
			std::string_view(SDL_GetStringProperty(SDL_GetGPUDeviceProperties(gpuDevice), SDL_PROP_GPU_DEVICE_NAME_STRING, "an unknown graphics card")),
			presentMode == SDL_GPU_PRESENTMODE_MAILBOX ? "Mailbox"
			: presentMode == SDL_GPU_PRESENTMODE_IMMEDIATE ? "Immediate"
			: "VSync"
		);
	// clang-format on

	if (SDL_SetGPUSwapchainParameters(
			gpuDevice,
			sdlWindow,
			SDL_GPU_SWAPCHAINCOMPOSITION_SDR,
			presentMode
		) == false)
	{
		SOLAR_LOG_ERR(
			RENDER,
			"Failed to set swapchain parameters: {}", SDL_GetError()
		);
	}

	const SDL_GPUTextureFormat swapchainFormat = SDL_GetGPUSwapchainTextureFormat(gpuDevice, sdlWindow);

	if (swapchainFormat == SDL_GPU_TEXTUREFORMAT_INVALID)
	{
		SOLAR_LOG_ERR(RENDER, "The window has no swapchain format: {}", SDL_GetError());
		return Error::RENDERER_FAILURE;
	}

	if (gpu->imGuiLayer.Initialize(gpuDevice, sdlWindow, swapchainFormat, presentMode) != Error::NONE)
	{
		return Error::RENDERER_FAILURE;
	}

	const GpuHandle<SDL_GPUShader> vertShader = LoadShader(
		gpuDevice,
		"shaders/Fullscreen.vert.spv",
		SDL_GPU_SHADERSTAGE_VERTEX,
		0,
		0,
		0,
		0
	);

	if (vertShader.Get() == nullptr)
	{
		return Error::RENDERER_FAILURE;
	}

	// Four uniform buffers: camera, palette, environment, scene. This has to match the number
	// of cbuffers the shader declares or the bindings silently slide along by one, and four
	// is also as many as SDL_GPU allows per stage. Eight storage textures: the model atlas and its
	// skip volume, the block patterns, the terrain's blocks, what is cut away, how light its rooms are and both kinds of beams. Three
	// storage buffers: models, instances and block colours
	const GpuHandle<SDL_GPUShader> sceneShader = LoadShader(gpuDevice, "shaders/Scene.frag.spv", SDL_GPU_SHADERSTAGE_FRAGMENT, 4, 8, 0, 4);

	// The same but for the beams, which it makes, and the buffers, which it has no use for
	const GpuHandle<SDL_GPUShader> beamShader = LoadShader(gpuDevice, "shaders/Beam.frag.spv", SDL_GPU_SHADERSTAGE_FRAGMENT, 4, 6, 0, 0);
	const GpuHandle<SDL_GPUShader> sunBeamShader = LoadShader(gpuDevice, "shaders/SunBeam.frag.spv", SDL_GPU_SHADERSTAGE_FRAGMENT, 4, 6, 0, 0);

	if (sceneShader.Get() == nullptr || beamShader.Get() == nullptr || sunBeamShader.Get() == nullptr)
	{
		return Error::RENDERER_FAILURE;
	}

	// This targets the offscreen texture, so the colour format is that texture's and not the
	// swapchain's
	SDL_GPUColorTargetDescription sceneTarget{};
	sceneTarget.format = sceneFormat;

	SDL_GPUGraphicsPipelineCreateInfo sceneInfo{};
	sceneInfo.vertex_shader = vertShader.Get();
	sceneInfo.fragment_shader = sceneShader.Get();
	sceneInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;

	sceneInfo.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
	sceneInfo.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;

	sceneInfo.target_info.color_target_descriptions = &sceneTarget;
	sceneInfo.target_info.num_color_targets = 1;

	gpu->scenePipeline = GpuHandle<SDL_GPUGraphicsPipeline>(gpuDevice, SDL_CreateGPUGraphicsPipeline(gpuDevice, &sceneInfo));

	if (gpu->scenePipeline.Get() == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to create the scene pipeline: {}", SDL_GetError());
		return Error::RENDERER_FAILURE;
	}

	SDL_GPUColorTargetDescription beamTarget{};
	beamTarget.format = beamFormat;

	SDL_GPUGraphicsPipelineCreateInfo beamInfo = sceneInfo;
	beamInfo.fragment_shader = beamShader.Get();
	beamInfo.target_info.color_target_descriptions = &beamTarget;

	gpu->beamPipeline = GpuHandle<SDL_GPUGraphicsPipeline>(gpuDevice, SDL_CreateGPUGraphicsPipeline(gpuDevice, &beamInfo));

	beamInfo.fragment_shader = sunBeamShader.Get();
	gpu->sunBeamPipeline = GpuHandle<SDL_GPUGraphicsPipeline>(gpuDevice, SDL_CreateGPUGraphicsPipeline(gpuDevice, &beamInfo));

	if (gpu->beamPipeline.Get() == nullptr || gpu->sunBeamPipeline.Get() == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to create the beam pipelines: {}", SDL_GetError());
		return Error::RENDERER_FAILURE;
	}

	const GpuHandle<SDL_GPUShader> blendShader = LoadShader(gpuDevice, "shaders/FrameBlend.frag.spv", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 0, 2, 0);

	if (blendShader.Get() == nullptr)
	{
		return Error::RENDERER_FAILURE;
	}

	SDL_GPUColorTargetDescription blendTarget{};
	blendTarget.format = sceneFormat;

	SDL_GPUGraphicsPipelineCreateInfo blendInfo{};
	blendInfo.vertex_shader = vertShader.Get();
	blendInfo.fragment_shader = blendShader.Get();
	blendInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
	blendInfo.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
	blendInfo.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
	blendInfo.target_info.color_target_descriptions = &blendTarget;
	blendInfo.target_info.num_color_targets = 1;

	gpu->blendPipeline = GpuHandle<SDL_GPUGraphicsPipeline>(gpuDevice, SDL_CreateGPUGraphicsPipeline(gpuDevice, &blendInfo));

	if (gpu->blendPipeline.Get() == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to create the frame blending pipeline: {}", SDL_GetError());
		return Error::RENDERER_FAILURE;
	}

	// The present pass reuses the same fullscreen triangle vertex shader.
	const GpuHandle<SDL_GPUShader> presentFragShader = LoadShader(
		gpuDevice,
		"shaders/Present.frag.spv",
		SDL_GPU_SHADERSTAGE_FRAGMENT,
		1,
		0,
		1,
		0
	);

	if (presentFragShader.Get() == nullptr)
	{
		return Error::RENDERER_FAILURE;
	}

	SDL_GPUColorTargetDescription presentTarget{};
	presentTarget.format = swapchainFormat;

	SDL_GPUGraphicsPipelineCreateInfo presentInfo{};
	presentInfo.vertex_shader = vertShader.Get();
	presentInfo.fragment_shader = presentFragShader.Get();
	presentInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;

	presentInfo.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
	presentInfo.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;

	presentInfo.target_info.color_target_descriptions = &presentTarget;
	presentInfo.target_info.num_color_targets = 1;

	gpu->presentPipeline = GpuHandle<SDL_GPUGraphicsPipeline>(
		gpuDevice, SDL_CreateGPUGraphicsPipeline(gpuDevice, &presentInfo)
	);

	if (gpu->presentPipeline.Get() == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to create present pipeline: {}", SDL_GetError());
		return Error::RENDERER_FAILURE;
	}

	// Drawn over the finished picture, so it is blended with what is there.
	// One uniform buffer, then the patterns and their colors.
	const GpuHandle<SDL_GPUShader> heldBlockShader =
		LoadShader(gpuDevice, "shaders/HeldBlock.frag.spv", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1, 0, 1);

	if (heldBlockShader.Get() == nullptr)
	{
		return Error::RENDERER_FAILURE;
	}

	SDL_GPUColorTargetDescription heldBlockTarget = presentTarget;
	heldBlockTarget.blend_state.enable_blend = true;
	heldBlockTarget.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
	heldBlockTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
	heldBlockTarget.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
	heldBlockTarget.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
	heldBlockTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
	heldBlockTarget.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;

	SDL_GPUGraphicsPipelineCreateInfo heldBlockInfo = presentInfo;
	heldBlockInfo.fragment_shader = heldBlockShader.Get();
	heldBlockInfo.target_info.color_target_descriptions = &heldBlockTarget;

	gpu->heldBlockPipeline =
		GpuHandle<SDL_GPUGraphicsPipeline>(gpuDevice, SDL_CreateGPUGraphicsPipeline(gpuDevice, &heldBlockInfo));

	if (gpu->heldBlockPipeline.Get() == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to create the pipeline for the held block: {}", SDL_GetError());
		return Error::RENDERER_FAILURE;
	}

	// The present pass only samples between two texels where a window pixel really covers both, so voxel edges stay as crisp
	// as with nearest while an upscale that is not a whole number stays even
	SDL_GPUSamplerCreateInfo samplerInfo{};
	samplerInfo.min_filter = SDL_GPU_FILTER_LINEAR;
	samplerInfo.mag_filter = SDL_GPU_FILTER_LINEAR;
	samplerInfo.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
	samplerInfo.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
	samplerInfo.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
	samplerInfo.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;

	gpu->sceneSampler = GpuHandle<SDL_GPUSampler>(gpuDevice, SDL_CreateGPUSampler(gpuDevice, &samplerInfo));

	if (gpu->sceneSampler.Get() == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to create sampler: {}", SDL_GetError());
		return Error::RENDERER_FAILURE;
	}

	// Made now rather than on the first frame, so the scene pass always has a buffer to bind
	if (EnsureCapacity(gpuDevice, gpu->instances, smallestFrameBuffer) == false || EnsureCapacity(gpuDevice, gpu->instanceTiles, smallestFrameBuffer) == false)
	{
		return Error::RENDERER_FAILURE;
	}

	SDL_GPUTextureCreateInfo sunBeamInfo{};
	sunBeamInfo.type = SDL_GPU_TEXTURETYPE_2D;
	sunBeamInfo.format = beamFormat;
	sunBeamInfo.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_GRAPHICS_STORAGE_READ;
	sunBeamInfo.width = shader::sunBeamTiles;
	sunBeamInfo.height = shader::sunBeamTiles;
	sunBeamInfo.layer_count_or_depth = 1;
	sunBeamInfo.num_levels = 1;

	gpu->sunBeamTexture = GpuHandle<SDL_GPUTexture>(gpuDevice, SDL_CreateGPUTexture(gpuDevice, &sunBeamInfo));

	if (gpu->sunBeamTexture.Get() == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to create the texture of the beams from the sun: {}", SDL_GetError());
		return Error::RENDERER_FAILURE;
	}

	if (CreateTerrainVolumes(*gpu) == false)
	{
		return Error::RENDERER_FAILURE;
	}

	return Error::NONE;
}

Error Renderer::SetVoxelModels(const VoxelModel* in_models, int in_count)
{
	SOLAR_ASSERT(gpu != nullptr, "SetVoxelModels called before Initialize");

	SDL_GPUDevice* const gpuDevice = gpu->device.Get();

	if (in_models == nullptr || in_count <= 0)
	{
		SOLAR_LOG_ERR(RENDER, "A scene needs at least one model, was given {}", in_count);
		return Error::INVALID_DATA;
	}

	// Models are stacked along Z, so the atlas is as wide and tall as the largest of them and as
	// deep as all of them together. Wasteful when their shapes disagree, and exactly what a real
	// brick pool replaces later
	IVec3 atlasSize = { 0, 0, 0 };
	IVec3 coarseAtlasSize = { 0, 0, 0 };

	// One palette serves the whole scene, so each color that any model uses is given a slot in it and the voxel
	// data is remapped to match as it uploads. Counting only the used colors matters because an artist can pick
	// them from anywhere in a model's 256
	std::vector<std::array<uint8_t, voxel::paletteSize>> paletteRemaps(in_count);
	std::vector<Vec4> usedColors;

	// Everything is built into locals and only swapped in once nothing else can fail, so a bad
	// reload leaves the scene that is already running exactly as it was
	std::vector<LoadedModel> layout(in_count);

	for (int index = 0; index < in_count; ++index)
	{
		const VoxelModel& model = in_models[index];

		if (model.grid == nullptr || model.palette == nullptr || model.voxelSize <= 0.0f)
		{
			SOLAR_LOG_ERR(RENDER, "Model {} is missing a grid, a palette or a voxel size", index);
			return Error::INVALID_DATA;
		}

		const IVec3 size = model.grid->size;

		if (size.x <= 0 || size.y <= 0 || size.z <= 0)
		{
			SOLAR_LOG_ERR(RENDER, "Model {} has an empty axis", index);
			return Error::INVALID_DATA;
		}

		bool materialUsed[voxel::paletteSize]{};

		for (const uint8_t material : model.grid->materials)
		{
			materialUsed[material] = true;
		}

		// Slots past the end wrap, but the scene is rejected below before any of them is used
		for (size_t material = 1; material < voxel::paletteSize; ++material)
		{
			if (materialUsed[material] == false)
			{
				continue;
			}

			const Vec4& color = model.palette->colours[material];
			const auto known = std::find(usedColors.begin(), usedColors.end(), color);

			paletteRemaps[index][material] = static_cast<uint8_t>(known - usedColors.begin() + 1);

			if (known == usedColors.end())
			{
				usedColors.push_back(color);
			}
		}

		// Rounded up, so a model whose size is not a whole number of cells still gets a cell
		// covering the remainder
		const IVec3 coarseSize = (size + (coarseCell - 1)) / coarseCell;

		layout[index].atlasOffset = { 0, 0, atlasSize.z };
		layout[index].size = size;
		layout[index].voxelSize = model.voxelSize;
		layout[index].coarseOffset = { 0, 0, coarseAtlasSize.z };
		layout[index].coarseSize = coarseSize;

		atlasSize.x = SDL_max(atlasSize.x, size.x);
		atlasSize.y = SDL_max(atlasSize.y, size.y);
		atlasSize.z += size.z;

		coarseAtlasSize.x = SDL_max(coarseAtlasSize.x, coarseSize.x);
		coarseAtlasSize.y = SDL_max(coarseAtlasSize.y, coarseSize.y);
		coarseAtlasSize.z += coarseSize.z;
	}

	const int paletteUsed = static_cast<int>(usedColors.size());

	// Index 0 stays air, so only the rest are available to share out
	if (paletteUsed >= static_cast<int>(voxel::paletteSize))
	{
		SOLAR_LOG_ERR(
			RENDER,
			"Scene models need {} palette entries, only {} exist",
			paletteUsed, voxel::paletteSize - 1
		);
		return Error::INVALID_DATA;
	}

	// Created alongside the old atlas rather than in its place, so the old one is still there to
	// fall back on if anything from here fails. Memory briefly holds both
	GpuHandle<SDL_GPUTexture> newVoxelTexture(gpuDevice, CreateVoxelTexture(gpuDevice, atlasSize));
	GpuHandle<SDL_GPUTexture> newCoarseTexture(gpuDevice, CreateVoxelTexture(gpuDevice, coarseAtlasSize));

	std::vector<shader::ModelData> modelData(in_count);

	for (int index = 0; index < in_count; ++index)
	{
		const LoadedModel& loaded = layout[index];

		modelData[index].place = Vec4(static_cast<float>(loaded.atlasOffset.z), static_cast<float>(loaded.coarseOffset.z), 0.0f, loaded.voxelSize);
		modelData[index].size = Vec4(loaded.size, 0.0f);
	}

	const size_t modelBytes = modelData.size() * sizeof(shader::ModelData);
	GpuHandle<SDL_GPUBuffer> newModelBuffer = CreateStorageBuffer(gpuDevice, modelBytes);

	if (newVoxelTexture.Get() == nullptr || newCoarseTexture.Get() == nullptr || newModelBuffer.Get() == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to create voxel atlas: {}", SDL_GetError());
		return Error::RENDERER_FAILURE;
	}

	SDL_GPUCommandBuffer* commandBuffer = SDL_AcquireGPUCommandBuffer(gpuDevice);

	if (commandBuffer == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to acquire command buffer for upload: {}", SDL_GetError());
		return Error::RENDERER_FAILURE;
	}

	voxel::Palette palette{};
	std::copy(usedColors.begin(), usedColors.end(), palette.colours.begin() + 1);

	// Released on the way out of this function, after the submit. SDL keeps each one alive until
	// its copy completes
	std::vector<GpuHandle<SDL_GPUTransferBuffer>> transferBuffers(in_count);
	std::vector<GpuHandle<SDL_GPUTransferBuffer>> coarseBuffers(in_count);
	SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(commandBuffer);

	const GpuHandle<SDL_GPUTransferBuffer> modelTransfer = UploadBuffer(
		gpuDevice, copyPass, newModelBuffer.Get(), modelData.data(), modelBytes
	);

	Error result = modelTransfer.Get() != nullptr ? Error::NONE : Error::RENDERER_FAILURE;

	for (int index = 0; index < in_count && result == Error::NONE; ++index)
	{
		const VoxelModel& model = in_models[index];
		const voxel::VoxelGrid& grid = *model.grid;
		const LoadedModel& loaded = layout[index];
		const std::array<uint8_t, voxel::paletteSize>& remap = paletteRemaps[index];

		// Both built in one pass: the materials remapped into the shared palette, and a cell
		// marked for every voxel that turns out to be solid. Air leaves each alone, so the
		// vectors start as all air and only the solid voxels are written
		std::vector<uint8_t> materials(grid.materials.size(), 0);
		std::vector<uint8_t> coarse(
			static_cast<size_t>(loaded.coarseSize.x) * loaded.coarseSize.y * loaded.coarseSize.z,
			0
		);

		for (int z = 0; z < grid.size.z; ++z)
		{
			for (int y = 0; y < grid.size.y; ++y)
			{
				for (int x = 0; x < grid.size.x; ++x)
				{
					const size_t at = voxel::VoxelIndex(grid.size, x, y, z);
					const uint8_t material = grid.materials[at];

					if (material == 0)
					{
						continue;
					}

					materials[at] = remap[material];

					coarse[voxel::VoxelIndex(
						loaded.coarseSize,
						x / coarseCell,
						y / coarseCell,
						z / coarseCell
					)] = 1;
				}
			}
		}

		transferBuffers[index] = UploadVoxels(
			gpuDevice, copyPass, newVoxelTexture.Get(), materials, grid.size, loaded.atlasOffset.z
		);

		coarseBuffers[index] = UploadVoxels(
			gpuDevice, copyPass, newCoarseTexture.Get(), coarse, loaded.coarseSize, loaded.coarseOffset.z
		);

		if (transferBuffers[index].Get() == nullptr || coarseBuffers[index].Get() == nullptr)
		{
			result = Error::RENDERER_FAILURE;
		}
	}
	SDL_EndGPUCopyPass(copyPass);
	SDL_SubmitGPUCommandBuffer(commandBuffer);

	if (result != Error::NONE)
	{
		return result;
	}

	// The old textures are released as these replace them, and SDL defers that until the GPU
	// has finished with them, so the frame already in flight keeps reading the old ones safely
	gpu->voxelTexture = std::move(newVoxelTexture);
	gpu->coarseTexture = std::move(newCoarseTexture);
	gpu->modelBuffer = std::move(newModelBuffer);
	gpu->loadedModels = std::move(layout);
	voxelPalette = palette;

	SOLAR_LOG_TRACE(
		RENDER,
		"Uploaded {} models into a {}x{}x{} atlas with a {}x{}x{} skip volume, {} palette entries",
		in_count,
		atlasSize.x, atlasSize.y, atlasSize.z,
		coarseAtlasSize.x, coarseAtlasSize.y, coarseAtlasSize.z,
		paletteUsed
	);

	return Error::NONE;
}

Error Renderer::SetBlockPatterns(
	std::span<const BlockPattern> in_patterns,
	std::span<const BlockLook> in_looks,
	bool& out_wasTerrainForgotten
)
{
	out_wasTerrainForgotten = false;

	SOLAR_ASSERT(gpu != nullptr, "SetBlockPatterns called before Initialize");

	if (AreUsable(in_patterns, in_looks) == false)
	{
		return Error::INVALID_DATA;
	}

	// Built beside the old one and swapped in only once the upload is under way, as models are.
	PatternLibrary library;

	if (MakeLibrary(gpu->device.Get(), nullptr, in_patterns, library) == false)
	{
		return Error::RENDERER_FAILURE;
	}

	gpu->patterns = std::move(library);

	// The resident chunks hold the numbers of patterns, which still mean the same if only what the
	// patterns look like has changed.
	if (std::equal(gpu->blockLooks.begin(), gpu->blockLooks.end(), in_looks.begin(), in_looks.end()) == false)
	{
		gpu->blockLooks.assign(in_looks.begin(), in_looks.end());
		out_wasTerrainForgotten = true;

		if (FillTerrain(*gpu, { { IVec3(0), terrainSlots * world::chunkBlocks } }, openAir) != Error::NONE)
		{
			return Error::RENDERER_FAILURE;
		}
	}

	SOLAR_LOG_TRACE(RENDER, "Uploaded {} block patterns for {} block types", in_patterns.size(), in_looks.size() - 1);

	return Error::NONE;
}

Error Renderer::AddBlockPatterns(std::span<const BlockPattern> in_patterns, std::span<const BlockLook> in_looks)
{
	SOLAR_ASSERT(gpu != nullptr, "AddBlockPatterns called before Initialize");

	const size_t firstLook = gpu->blockLooks.size();
	const int firstPattern = gpu->patterns.count;

	// Whatever goes wrong, the types after these still have to end up in the right places.
	gpu->blockLooks.resize(firstLook + in_looks.size());

	if (AreUsable(in_patterns, in_looks) == false)
	{
		return Error::INVALID_DATA;
	}

	if (in_patterns.empty())
	{
		return Error::NONE;
	}

	if (static_cast<size_t>(firstPattern) + in_patterns.size() > shader::gpuBlockPatternMask)
	{
		SOLAR_LOG_ERR(RENDER, "There is no room for {} more block patterns", in_patterns.size());
		return Error::INVALID_DATA;
	}

	PatternLibrary library;

	if (MakeLibrary(gpu->device.Get(), &gpu->patterns, in_patterns, library) == false)
	{
		return Error::RENDERER_FAILURE;
	}

	gpu->patterns = std::move(library);

	for (size_t index = 0; index < in_looks.size(); ++index)
	{
		BlockLook& look = gpu->blockLooks[firstLook + index];
		look = in_looks[index];
		look.firstPattern += firstPattern;
	}

	SOLAR_LOG_TRACE(RENDER, "Added {} block patterns for {} block types", in_patterns.size(), in_looks.size());

	return Error::NONE;
}

IVec3 Renderer::GetTerrainRegionSize()
{
	return terrainSlots;
}

Error Renderer::SetTerrainRegion(const IVec3& in_minChunk)
{
	SOLAR_ASSERT(gpu != nullptr, "SetTerrainRegion called before Initialize");

	if (in_minChunk == gpu->terrainMin)
	{
		return Error::NONE;
	}

	const IVec3 oldMin = gpu->terrainMin;
	gpu->terrainMin = in_minChunk;

	// The part of the region that was in it before as well, in chunks from its new corner
	const IVec3 keptLow = glm::max(oldMin - in_minChunk, IVec3(0));
	const IVec3 keptHigh = glm::min(oldMin - in_minChunk + terrainSlots, terrainSlots);

	// With nothing kept there is nothing solid anywhere, so open air is exact. Otherwise a kept chunk
	// may be solid right beside one that arrived
	if (glm::any(glm::lessThanEqual(keptHigh, keptLow)))
	{
		return FillTerrain(*gpu, { { IVec3(0), terrainSlots * world::chunkBlocks } }, openAir);
	}

	// Everything else is new, and becomes air until its chunks arrive, since the shader reads every block a ray crosses and
	// must not draw what used to be there. Taken off a side at a time, so that no two of them overlap
	std::vector<TerrainBox> arrived;
	TerrainBox rest = { IVec3(0), terrainSlots * world::chunkBlocks };

	for (int axis = 0; axis < 3; ++axis)
	{
		const int low = keptLow[axis] * world::chunkBlocks;
		const int high = keptHigh[axis] * world::chunkBlocks;

		if (rest.low[axis] < low)
		{
			arrived.push_back(rest);
			arrived.back().high[axis] = low;
		}

		if (high < rest.high[axis])
		{
			arrived.push_back(rest);
			arrived.back().low[axis] = high;
		}

		rest.low[axis] = low;
		rest.high[axis] = high;
	}

	return FillTerrain(*gpu, arrived, unknownAir);
}

namespace
{
// How much has aged at each corner of a block that ages, which is the least of any block of its sort that meets there.
std::array<float, 8> GetAgedShares(
	const TerrainChunk& in_chunk,
	const IVec3& in_block,
	const BlockLook& in_look,
	const std::vector<BlockLook>& in_looks
)
{
	std::array<float, 8> shares;
	shares.fill(in_look.aged);

	for (int neighbor = 0; neighbor < 27; ++neighbor)
	{
		const IVec3 step(neighbor % 3 - 1, neighbor / 3 % 3 - 1, neighbor / 9 - 1);
		const IVec3 place = in_block + step;

		// Shifted rather than divided, so that -1 is in the chunk before.
		const IVec3 chunk(place.x >> 5, place.y >> 5, place.z >> 5);
		static_assert(world::chunkBlocks == 1 << 5);

		const world::BlockEntry* const blocks =
			chunk == IVec3(0) ? in_chunk.blocks : in_chunk.around[ChunkAround(chunk)];

		if (blocks == nullptr)
		{
			continue;
		}

		const IVec3 inside = place - chunk * world::chunkBlocks;
		const world::BlockType type = world::BlockTypeOf(blocks[world::ChunkBlockIndex(inside.x, inside.y, inside.z)]);

		if (type.value >= in_looks.size())
		{
			continue;
		}

		const BlockLook& look = in_looks[type.value];

		if (look.agingSort != in_look.agingSort || look.aged >= in_look.aged)
		{
			continue;
		}

		for (int corner = 0; corner < 8; ++corner)
		{
			const IVec3 side((corner & 1) * 2 - 1, (corner >> 1 & 1) * 2 - 1, (corner >> 2) * 2 - 1);
			const bool isTouched = (step.x == 0 || step.x == side.x) && (step.y == 0 || step.y == side.y) &&
				(step.z == 0 || step.z == side.z);

			if (isTouched)
			{
				shares[static_cast<size_t>(corner)] = std::min(shares[static_cast<size_t>(corner)], look.aged);
			}
		}
	}

	return shares;
}
}

const BlockLook* Renderer::FindBlockLook(world::BlockType in_type) const
{
	return gpu != nullptr && in_type.value < gpu->blockLooks.size() ? &gpu->blockLooks[in_type.value] : nullptr;
}

Error Renderer::SetTerrainChunks(const TerrainChunk* in_chunks, int in_count)
{
	SOLAR_ASSERT(gpu != nullptr, "SetTerrainChunks called before Initialize");

	SDL_GPUDevice* const gpuDevice = gpu->device.Get();
	const std::vector<BlockLook>& looks = gpu->blockLooks;

	// Every chunk is resolved straight into one transfer buffer, a whole chunk each
	constexpr size_t chunkBytes = sizeof(uint32_t) * world::chunkBlockCount;
	const size_t totalBytes = chunkBytes * static_cast<size_t>(std::max(in_count, 0));

	if (totalBytes == 0)
	{
		return Error::NONE;
	}

	if (totalBytes > gpu->terrainTransferBytes)
	{
		const size_t grownBytes = std::max(totalBytes, gpu->terrainTransferBytes * 2);

		SDL_GPUTransferBufferCreateInfo transferInfo{};
		transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		transferInfo.size = static_cast<Uint32>(grownBytes);

		gpu->terrainTransfer = GpuHandle<SDL_GPUTransferBuffer>(gpuDevice, SDL_CreateGPUTransferBuffer(gpuDevice, &transferInfo));
		gpu->terrainTransferBytes = gpu->terrainTransfer.Get() != nullptr ? grownBytes : 0;

		if (gpu->terrainTransfer.Get() == nullptr)
		{
			SOLAR_LOG_ERR(RENDER, "Failed to create a transfer buffer for terrain: {}", SDL_GetError());
			return Error::RENDERER_FAILURE;
		}
	}

	uint32_t* const mapped = static_cast<uint32_t*>(SDL_MapGPUTransferBuffer(gpuDevice, gpu->terrainTransfer.Get(), true));

	if (mapped == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to map a transfer buffer for terrain: {}", SDL_GetError());
		return Error::RENDERER_FAILURE;
	}

	// The chunks sent, and where each one's blocks sit in the transfer buffer
	std::vector<ChangedChunk> changed;
	int skipped = 0;

	for (int index = 0; index < in_count; ++index)
	{
		const TerrainChunk& chunk = in_chunks[index];
		const IVec3 fromMin = chunk.coord - gpu->terrainMin;

		if (chunk.blocks == nullptr || glm::any(glm::lessThan(fromMin, IVec3(0))) || glm::any(glm::greaterThanEqual(fromMin, terrainSlots)))
		{
			++skipped;
			continue;
		}

		// Each block resolved to the exact pattern it is drawn with, so the shader reads it straight
		// out. A type with no look, or one registered after the patterns were sent, is drawn as air.
		// Air is written as zero and the distance passes give it its distance
		uint32_t* const out = mapped + changed.size() * world::chunkBlockCount;
		int top = 0;

		const int64_t cornerX = static_cast<int64_t>(chunk.coord.x) * world::chunkBlocks;
		const int64_t cornerY = static_cast<int64_t>(chunk.coord.y) * world::chunkBlocks;
		const int64_t cornerZ = static_cast<int64_t>(chunk.coord.z) * world::chunkBlocks;
		ChunkAge age(chunk.coord);

		for (int z = 0; z < world::chunkBlocks; ++z)
		{
			for (int y = 0; y < world::chunkBlocks; ++y)
			{
				for (int x = 0; x < world::chunkBlocks; ++x)
				{
					const int blockIndex = world::ChunkBlockIndex(x, y, z);
					const world::BlockEntry entry = chunk.blocks[blockIndex];
					const world::BlockType type = world::BlockTypeOf(entry);

					out[blockIndex] = 0;

					if (type == world::airBlock || type.value >= looks.size() || looks[type.value].variantCount <= 0)
					{
						continue;
					}

					const BlockLook& look = looks[type.value];
					const uint32_t hash = HashBlock(cornerX + x, cornerY + y, cornerZ + z);

					// The top two bits, which the variant hardly depends on
					const uint32_t orientation = look.hasRandomTurn ? hash >> 30 : world::BlockOrientationOf(entry);

					uint32_t variant = hash % static_cast<uint32_t>(look.variantCount);

					if (look.aged > 0.0f)
					{
						const std::array<float, 8> shares = GetAgedShares(chunk, { x, y, z }, look, looks);
						const int corners = age.GetCorners({ x, y, z }, orientation & 3u, shares);
						variant = static_cast<uint32_t>(AgedPattern(corners, hash));
					}

					const uint32_t pattern = static_cast<uint32_t>(look.firstPattern) + variant;

					out[blockIndex] = (pattern + 1) | (orientation << shader::gpuBlockOrientationShift);
					top = std::max(top, y + 1);
				}
			}
		}

		const IVec3 slot(
			WrapSlot(chunk.coord.x, terrainSlots.x),
			WrapSlot(chunk.coord.y, terrainSlots.y),
			WrapSlot(chunk.coord.z, terrainSlots.z)
		);

		uint8_t& slotTop = gpu->chunkTops[static_cast<size_t>((slot.z * terrainSlots.y + slot.y) * terrainSlots.x + slot.x)];

		changed.push_back({ .chunk = fromMin, .reachesNeighbours = top > 0 || slotTop != 0 });
		slotTop = static_cast<uint8_t>(top);
	}

	SDL_UnmapGPUTransferBuffer(gpuDevice, gpu->terrainTransfer.Get());

	if (skipped > 0)
	{
		SOLAR_LOG_WARN(RENDER, "Skipped {} terrain chunks that were outside the resident area or had no blocks", skipped);
	}

	return UploadTerrain(changed);
}

Error Renderer::UploadTerrain(const std::vector<ChangedChunk>& in_changedChunks)
{
	if (in_changedChunks.empty())
	{
		return Error::NONE;
	}

	SDL_GPUDevice* const gpuDevice = gpu->device.Get();
	SDL_GPUCommandBuffer* commandBuffer = SDL_AcquireGPUCommandBuffer(gpuDevice);

	if (commandBuffer == nullptr)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to acquire a command buffer for terrain: {}", SDL_GetError());
		return Error::RENDERER_FAILURE;
	}

	// Every chunk's blocks go in before any distance is worked out, so chunks sent together see each
	// other
	SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(commandBuffer);

	for (size_t index = 0; index < in_changedChunks.size(); ++index)
	{
		const IVec3 corner = (gpu->terrainMin + in_changedChunks[index].chunk) * world::chunkBlocks;

		SDL_GPUTextureTransferInfo source{};
		source.transfer_buffer = gpu->terrainTransfer.Get();
		source.offset = static_cast<Uint32>(index * sizeof(uint32_t) * world::chunkBlockCount);

		SDL_GPUTextureRegion destination{};
		destination.texture = gpu->terrainBlockTexture.Get();
		destination.x = static_cast<Uint32>(corner.x & (terrainBlocksX - 1));
		destination.y = static_cast<Uint32>(corner.y & (terrainBlocksY - 1));
		destination.z = static_cast<Uint32>(corner.z & (terrainBlocksZ - 1));
		destination.w = world::chunkBlocks;
		destination.h = world::chunkBlocks;
		destination.d = world::chunkBlocks;

		SDL_UploadToGPUTexture(copyPass, &source, &destination, false);
	}

	SDL_EndGPUCopyPass(copyPass);

	const auto getBox = [](const ChangedChunk& in_changed)
	{
		const IVec3 low = in_changed.chunk * world::chunkBlocks;
		return TerrainBox{ low, low + world::chunkBlocks };
	};

	std::vector<TerrainBox> boxes;
	std::vector<TerrainBox> reaching;
	std::vector<TerrainBox> alone;

	for (const ChangedChunk& changed : in_changedChunks)
	{
		boxes.push_back(getBox(changed));
		(changed.reachesNeighbours ? reaching : alone).push_back(boxes.back());
	}

	// They arrive whole
	(void)FadeTerrain(*gpu, commandBuffer, boxes, true);

	JoinBoxes(reaching);
	JoinBoxes(alone);

	// A block's distance can change as far away as the limit, so it is redone that far around what has changed
	for (const TerrainBox& box : reaching)
	{
		FindTerrainDistances(*gpu, commandBuffer, box, blockDistanceLimit);
	}

	for (const TerrainBox& box : alone)
	{
		FindTerrainDistances(*gpu, commandBuffer, box, 0);
	}

	SDL_SubmitGPUCommandBuffer(commandBuffer);

	return Error::NONE;
}

bool Renderer::EnsureSceneTexture(int in_width, int in_height)
{
	if (gpu->sceneTexture.Get() != nullptr && sceneWidth == in_width && sceneHeight == in_height)
	{
		return true;
	}

	gpu->sceneTexture.Reset();
	blendedFrames = 0;

	SDL_GPUTextureCreateInfo info{};
	info.type = SDL_GPU_TEXTURETYPE_2D;
	info.format = sceneFormat;
	info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
	info.width = static_cast<Uint32>(in_width);
	info.height = static_cast<Uint32>(in_height);
	info.layer_count_or_depth = 1;
	info.num_levels = 1;

	gpu->sceneTexture = GpuHandle<SDL_GPUTexture>(
		gpu->device.Get(), SDL_CreateGPUTexture(gpu->device.Get(), &info)
	);

	bool hasBlended = true;

	for (GpuHandle<SDL_GPUTexture>& texture : gpu->blendedTextures)
	{
		texture.Reset();
		texture = GpuHandle<SDL_GPUTexture>(gpu->device.Get(), SDL_CreateGPUTexture(gpu->device.Get(), &info));
		hasBlended = hasBlended && texture.Get() != nullptr;
	}

	SDL_GPUTextureCreateInfo beamInfo = info;
	beamInfo.format = beamFormat;
	beamInfo.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_GRAPHICS_STORAGE_READ;
	beamInfo.width = static_cast<Uint32>((in_width + shader::beamTile - 1) / shader::beamTile);
	beamInfo.height = static_cast<Uint32>((in_height + shader::beamTile - 1) / shader::beamTile);

	gpu->beamTexture.Reset();
	gpu->beamTexture = GpuHandle<SDL_GPUTexture>(gpu->device.Get(), SDL_CreateGPUTexture(gpu->device.Get(), &beamInfo));

	if (gpu->sceneTexture.Get() == nullptr || gpu->beamTexture.Get() == nullptr || hasBlended == false)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to create scene texture: {}", SDL_GetError());
		gpu->sceneTexture.Reset();
		sceneWidth = 0;
		sceneHeight = 0;
		return false;
	}

	sceneWidth = in_width;
	sceneHeight = in_height;

	SOLAR_LOG_TRACE(RENDER, "Scene target is {}x{}", sceneWidth, sceneHeight);

	return true;
}

void Renderer::WaitUntilReady()
{
	SOLAR_ASSERT(gpu != nullptr, "WaitUntilReady called before Initialize");

	// If this fails so will drawing, which reports it
	(void)SDL_WaitForGPUSwapchain(gpu->device.Get(), gpu->device.GetClaimedWindow());
}

void Renderer::Render(
	const Camera& in_camera,
	const VoxelInstance* in_instances,
	int in_instanceCount,
	DebugUiContext& inout_debugUi
)
{
	SOLAR_ASSERT(gpu != nullptr, "Render called before Initialize");

	SDL_GPUDevice* const gpuDevice = gpu->device.Get();
	SDL_Window* const sdlWindow = gpu->device.GetClaimedWindow();

	SDL_GPUCommandBuffer* commandBuffer = SDL_AcquireGPUCommandBuffer(gpuDevice);

	if (commandBuffer == nullptr)
	{
		SOLAR_LOG_ERR(
			RENDER,
			"Failed to acquire GPU command buffer: {}", SDL_GetError()
		);
		return;
	}

	SDL_GPUTexture* swapchainTexture = nullptr;
	Uint32 swapchainWidth = 0;
	Uint32 swapchainHeight = 0;

	if (SDL_WaitAndAcquireGPUSwapchainTexture(
			commandBuffer,
			sdlWindow,
			&swapchainTexture,
			&swapchainWidth,
			&swapchainHeight
		) == false)
	{
		SOLAR_LOG_ERR(
			RENDER,
			"Failed to acquire swapchain texture: {}", SDL_GetError()
		);

		// The command buffer has been acquired, so it must be disposed of either
		// way or it leaks.
		SDL_CancelGPUCommandBuffer(commandBuffer);
		return;
	}

	if (swapchainTexture == nullptr) // Minimised or occluded - not an error
	{
		SDL_SubmitGPUCommandBuffer(commandBuffer);
		return;
	}

	// The width follows the window's shape, so every screen pixel is scaled by the same amount on
	// both axes, give or take the rounding of a single column
	const int windowHeight = SDL_max(1, static_cast<int>(swapchainHeight));

	// The same on every screen, so a voxel covers the same number of pixels whatever the monitor. Never more than the window
	// has, as scaling down would throw away rendered detail as speckle
	const int targetHeight = SDL_min(windowHeight, SDL_max(post.sceneLines, 1));
	const int targetWidth = SDL_max(1, static_cast<int>(static_cast<int64_t>(swapchainWidth) * targetHeight / windowHeight));

	if (EnsureSceneTexture(targetWidth, targetHeight) == false)
	{
		// Submitted rather than cancelled: SDL makes it an error to cancel a command buffer
		// that has acquired a swapchain texture, so the only way out from here is to send an
		// empty frame
		SDL_SubmitGPUCommandBuffer(commandBuffer);
		return;
	}

	gpu->imGuiLayer.NewFrame();

	if (debugUiCallback != nullptr)
	{
		// Filled in here rather than by the caller: the internal resolution is
		// derived from the swapchain, so this is the only place that knows it.
		inout_debugUi.sceneWidth = sceneWidth;
		inout_debugUi.sceneHeight = sceneHeight;

		debugUiCallback(inout_debugUi);
	}

	// Uploads buffers through a copy pass, so it cannot run inside a render pass.
	gpu->imGuiLayer.PrepareDraw(commandBuffer);

	// Also a copy pass, for the same reason. A failed upload draws an empty scene rather than
	// whatever the buffer held last
	// Everything the shader sees is measured from the corner of the camera's chunk, so its floats
	// stay small wherever the camera is. A whole chunk rather than the camera itself, so block
	// boundaries stay on whole numbers and the shader can add the chunk back to get exact blocks
	const IVec3 originChunk = IVec3(glm::floor(in_camera.position / chunkMetres));
	const Vec3 origin = Vec3(originChunk) * chunkMetres;

	Camera relativeCamera = in_camera;
	relativeCamera.position -= origin;

	BuildInstances(*gpu, in_instances, in_instanceCount, relativeCamera.position, origin);

	const std::optional<int> terrainTop = FindTerrainTop(*gpu);

	// Without either the world is drawn whole, or as it was
	const bool hasCutaway = UploadCutaway(*gpu, commandBuffer, cutaway);
	(void)UpdateFades(*gpu, commandBuffer, cutaway.fades, terrainTop.value_or(0));

	// The heatmap is a count for each pixel rather than a picture, so it is shown as it is
	const float frameBlending = glm::clamp(post.frameBlending, 0.0f, 0.95f);
	const bool isBlending = frameBlending > 0.0f && shading.heatmap == ShadingSettings::Heatmap::OFF;

	constexpr int framesUntilSteady = 10;

	// Four places in the pixel in turn, no two in the same row or column. Each is across from the one before,
	// so what is left of the difference between them changes too fast to notice
	constexpr Vec2 aims[] = { { -0.125f, -0.375f }, { 0.125f, 0.375f }, { 0.375f, -0.125f }, { -0.375f, 0.125f } };
	Vec2 rayOffset = { 0.0f, 0.0f };

	if (isBlending)
	{
		rayOffset = aims[blendedFrames % 4] * 2.0f / Vec2(static_cast<float>(sceneWidth), static_cast<float>(sceneHeight));
	}

	// Pass 1: the scene, at internal resolution
	{
		// Aspect from the scene target, not the window: rounding to whole
		// pixels means they differ slightly, and the rays must match what is
		// actually being rendered into.
		const float sceneAspect = static_cast<float>(sceneWidth) / static_cast<float>(sceneHeight);
		const CameraData cameraData = MakeCameraData(relativeCamera, sceneAspect, sceneHeight, shading, rayOffset);

		const EnvironmentData environmentData = MakeEnvironmentData(lights, atmosphere);

		shader::SceneConstants sceneData;

		sceneData.counts = Vec4(
			0.0f,
			terrainTop.has_value() ? 1.0f : 0.0f,
			static_cast<float>(terrainTop.value_or(0) - originChunk.y * world::chunkBlocks),
			static_cast<float>(FindInstanceShowingThrough(*gpu))
		);

		const Vec3 sunDirection = Vec3(environmentData.light.keyDirection);

		ListInstances(*gpu, relativeCamera, sceneAspect, sunDirection, sceneData);
		const bool hasInstances = UploadInstances(*gpu, commandBuffer);

		PlaceSunBeams(sunDirection, terrainFadeCentre, origin, sceneData);
		sceneData.originChunk = shader::int4(originChunk, 0);
		sceneData.terrainMin = shader::int4(gpu->terrainMin, 0);

		// Where it starts is a share of where it ends, so a nearer edge fades sooner too
		const Vec3 fadeCentre = terrainFadeCentre - origin;
		sceneData.terrainFade = Vec4(fadeCentre.x, fadeCentre.z, terrainFadeRadius * 0.7f, terrainFadeRadius);

		const glm::i64vec3 originBlock = glm::i64vec3(originChunk) * static_cast<int64_t>(world::chunkBlocks);

		// The one shown now always comes first, whichever half of the texture it is in
		for (size_t place = 0; place < cutaway.maps.size(); ++place)
		{
			const size_t slot = place == 0 ? static_cast<size_t>(cutaway.current) : 1 - static_cast<size_t>(cutaway.current);
			const CutawayMap* const map = cutaway.maps[slot];

			sceneData.cutaways[place] = shader::CutawayConstants{};
			sceneData.litRooms[place] = shader::int4(0, 0, 0, -1);
			sceneData.roomLights[place] = Vec4(0.0f, 0.0f, 1.0f, 0.0f);

			if (hasCutaway && map != nullptr)
			{
				const int firstLayer = static_cast<int>(slot) * shader::cutawayLayers;
				sceneData.cutaways[place] = MakeCutawayConstants(*map, originBlock, firstLayer);
				sceneData.litRooms[place] = MakeLitRoom(*map, originBlock, static_cast<int>(slot));
				sceneData.roomLights[place] = Vec4(map->sun, map->shadowReach, map->outside, 0.0f);
			}
		}

		sceneData.cutaway = Vec4(cutaway.progress, cutaway.outline, 0.0f, 0.0f);
		sceneData.pixel = Vec4(1.0f / static_cast<float>(sceneWidth), 1.0f / static_cast<float>(sceneHeight), 0.0f, 0.0f);

		SDL_PushGPUFragmentUniformData(commandBuffer, 0, &cameraData, sizeof(cameraData));
		SDL_PushGPUFragmentUniformData(
			commandBuffer, 1, voxelPalette.colours.data(),
			static_cast<Uint32>(voxelPalette.colours.size() * sizeof(Vec4))
		);
		SDL_PushGPUFragmentUniformData(commandBuffer, 2, &environmentData, sizeof(environmentData));
		SDL_PushGPUFragmentUniformData(commandBuffer, 3, &sceneData, sizeof(sceneData));

		// Until a scene has uploaded there is no atlas to bind, so the target is cleared and
		// nothing is drawn rather than handing the shader a null texture
		const bool hasScene = hasInstances && gpu->voxelTexture.Get() != nullptr && gpu->coarseTexture.Get() != nullptr && gpu->modelBuffer.Get() != nullptr;

		SDL_GPUTexture* const volumes[] = {
			gpu->voxelTexture.Get(),
			gpu->coarseTexture.Get(),
			gpu->patterns.texture.Get(),
			gpu->terrainBlockTexture.Get(),
			gpu->cutawayTexture.Get(),
			gpu->roomLightTexture.Get(),
			gpu->beamTexture.Get(),
			gpu->sunBeamTexture.Get(),
		};

		// What the passes that find the beams need, which is all but those
		constexpr Uint32 beamVolumeCount = 6;

		SDL_GPUBuffer* const buffers[] = {
			gpu->modelBuffer.Get(),
			gpu->instances.buffer.Get(),
			gpu->patterns.colors.Get(),
			gpu->instanceTiles.buffer.Get(),
		};

		if (hasScene)
		{
			SDL_GPUColorTargetInfo beamTarget{};
			beamTarget.texture = gpu->beamTexture.Get();
			beamTarget.load_op = SDL_GPU_LOADOP_DONT_CARE;
			beamTarget.store_op = SDL_GPU_STOREOP_STORE;

			SDL_GPURenderPass* beamPass = SDL_BeginGPURenderPass(commandBuffer, &beamTarget, 1, nullptr);
			SDL_BindGPUGraphicsPipeline(beamPass, gpu->beamPipeline.Get());
			SDL_BindGPUFragmentStorageTextures(beamPass, 0, volumes, beamVolumeCount);
			SDL_DrawGPUPrimitives(beamPass, 3, 1, 0, 0);
			SDL_EndGPURenderPass(beamPass);

			SunBeamSource sunBeamSource;
			sunBeamSource.sunDirection = sunDirection;
			sunBeamSource.tileX = sceneData.sunBeamX;
			sunBeamSource.tileY = sceneData.sunBeamY;
			sunBeamSource.originChunk = originChunk;
			sunBeamSource.terrainMin = gpu->terrainMin;
			sunBeamSource.terrainTop = terrainTop.value_or(0);
			sunBeamSource.terrainRevision = gpu->terrainRevision;

			if (sunBeamSource != gpu->sunBeamSource)
			{
				gpu->sunBeamSource = sunBeamSource;
				beamTarget.texture = gpu->sunBeamTexture.Get();

				SDL_GPURenderPass* sunBeamPass = SDL_BeginGPURenderPass(commandBuffer, &beamTarget, 1, nullptr);
				SDL_BindGPUGraphicsPipeline(sunBeamPass, gpu->sunBeamPipeline.Get());
				SDL_BindGPUFragmentStorageTextures(sunBeamPass, 0, volumes, beamVolumeCount);
				SDL_DrawGPUPrimitives(sunBeamPass, 3, 1, 0, 0);
				SDL_EndGPURenderPass(sunBeamPass);
			}
		}

		SDL_GPUColorTargetInfo target{};
		target.texture = gpu->sceneTexture.Get();

		// The fullscreen triangle writes a colour on every path, so every texel is
		// written and there is nothing here worth clearing or preserving. If a pass is ever
		// added that does not cover the target, this goes back to a clear - the symptom
		// would be the previous frame showing through rather than a known colour
		target.load_op = hasScene ? SDL_GPU_LOADOP_DONT_CARE : SDL_GPU_LOADOP_CLEAR;
		target.store_op = SDL_GPU_STOREOP_STORE;
		target.clear_color = { 0.0f, 0.0f, 0.0f, 1.0f };

		SDL_GPURenderPass* scenePass = SDL_BeginGPURenderPass(commandBuffer, &target, 1, nullptr);

		if (hasScene)
		{
			SDL_BindGPUGraphicsPipeline(scenePass, gpu->scenePipeline.Get());
			SDL_BindGPUFragmentStorageTextures(scenePass, 0, volumes, SDL_arraysize(volumes));
			SDL_BindGPUFragmentStorageBuffers(scenePass, 0, buffers, SDL_arraysize(buffers));
			SDL_DrawGPUPrimitives(scenePass, 3, 1, 0, 0);
		}

		SDL_EndGPURenderPass(scenePass);
	}

	SDL_GPUTexture* finishedTexture = gpu->sceneTexture.Get();

	// Pass 2: blend it with the frames before
	if (isBlending)
	{
		SDL_GPUTexture* const blended = gpu->blendedTextures[static_cast<size_t>(blendedFrames % 2)].Get();
		SDL_GPUTexture* const history = gpu->blendedTextures[static_cast<size_t>((blendedFrames + 1) % 2)].Get();

		SDL_GPUColorTargetInfo target{};
		target.texture = blended;
		target.load_op = SDL_GPU_LOADOP_DONT_CARE;
		target.store_op = SDL_GPU_STOREOP_STORE;

		SDL_GPURenderPass* blendPass = SDL_BeginGPURenderPass(commandBuffer, &target, 1, nullptr);

		const SDL_GPUTextureSamplerBinding bindings[] = {
			{ gpu->sceneTexture.Get(), gpu->sceneSampler.Get() },
			{ history, gpu->sceneSampler.Get() },
		};

		const float aspect = static_cast<float>(sceneWidth) / static_cast<float>(sceneHeight);
		const float scale = glm::tan(relativeCamera.fovY * 0.5f);
		const float lastScale = glm::tan(lastCamera.fovY * 0.5f);
		const CameraBasis basis = GetCameraBasis(relativeCamera);
		const CameraBasis lastBasis = GetCameraBasis(lastCamera);

		// Until there have been a few frames, each counts for as much as the others
		const float kept = glm::min(static_cast<float>(blendedFrames) / static_cast<float>(blendedFrames + 1), frameBlending);

		// Once the camera has been still for long enough that nothing soft is left from moving, more is kept.
		// Any sooner and the picture could be seen sharpening after each stop
		const bool hasMoved = glm::distance(in_camera.position, lastCamera.position) > 0.0005f || glm::dot(basis.forward, lastBasis.forward) < 0.9999999f || in_camera.fovY != lastCamera.fovY;
		stillFrames = hasMoved ? 0 : glm::min(stillFrames + 1, framesUntilSteady);

		const bool isStill = stillFrames >= framesUntilSteady;
		const float steadyKept = 1.0f - (1.0f - kept) * 0.25f;

		const Vec4 blendData[] = {
			{ static_cast<float>(sceneWidth), static_cast<float>(sceneHeight), kept, isStill ? steadyKept : kept },
			Vec4(relativeCamera.position, 0.0f),
			Vec4(basis.right * scale * aspect, 0.0f),
			Vec4(basis.up * scale, 0.0f),
			Vec4(basis.forward, 0.0f),
			Vec4(lastCamera.position - origin, 0.0f),
			Vec4(lastBasis.right, lastScale * aspect),
			Vec4(lastBasis.up, lastScale),
			Vec4(lastBasis.forward, 0.0f),
		};

		SDL_PushGPUFragmentUniformData(commandBuffer, 0, &blendData, sizeof(blendData));
		SDL_BindGPUGraphicsPipeline(blendPass, gpu->blendPipeline.Get());
		SDL_BindGPUFragmentSamplers(blendPass, 0, bindings, 2);
		SDL_DrawGPUPrimitives(blendPass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(blendPass);

		finishedTexture = blended;
		lastCamera = in_camera;

		// Wraps well before it could overflow, to a multiple of both the two textures and the four aims
		blendedFrames = blendedFrames >= 1 << 20 ? 1 << 10 : blendedFrames + 1;
	}
	else
	{
		blendedFrames = 0;
	}

	// Pass 3: upscale to the swapchain, then the UI on top at full resolution.
	const auto present = [&](SDL_GPUTexture* in_target, bool in_hasUi)
	{
		SDL_GPUColorTargetInfo target{};
		target.texture = in_target;

		// All of it is drawn over, and clearing it first takes about 0.6 ms on an integrated graphics card
		target.load_op = SDL_GPU_LOADOP_DONT_CARE;
		target.store_op = SDL_GPU_STOREOP_STORE;

		SDL_GPURenderPass* presentPass = SDL_BeginGPURenderPass(commandBuffer, &target, 1, nullptr);

		SDL_GPUViewport viewport{};
		viewport.w = static_cast<float>(swapchainWidth);
		viewport.h = static_cast<float>(swapchainHeight);
		viewport.min_depth = 0.0f;
		viewport.max_depth = 1.0f;

		SDL_SetGPUViewport(presentPass, &viewport);

		SDL_GPUTextureSamplerBinding binding{};
		binding.texture = finishedTexture;
		binding.sampler = gpu->sceneSampler.Get();

		const Vec4 presentData[] = {
			{
				static_cast<float>(sceneWidth),
				static_cast<float>(sceneHeight),
				lights.exposure,
				shading.heatmap != ShadingSettings::Heatmap::OFF ? 1.0f : 0.0f,
			},
			{
				static_cast<float>(swapchainWidth),
				static_cast<float>(swapchainHeight),
				post.vignette ? post.vignetteStrength : 0.0f,
				0.0f,
			},
		};

		SDL_PushGPUFragmentUniformData(commandBuffer, 0, &presentData, sizeof(presentData));

		SDL_BindGPUGraphicsPipeline(presentPass, gpu->presentPipeline.Get());
		SDL_BindGPUFragmentSamplers(presentPass, 0, &binding, 1);
		SDL_DrawGPUPrimitives(presentPass, 3, 1, 0, 0);

		DrawHeldBlock(*gpu, commandBuffer, presentPass, heldBlock, { swapchainWidth, swapchainHeight });

		// The UI is not part of the upscale, so it draws over the whole window.
		if (in_hasUi)
		{
			gpu->imGuiLayer.Draw(commandBuffer, presentPass);
		}

		SDL_EndGPURenderPass(presentPass);
	};

	present(swapchainTexture, true);

	if (savedFramePath.empty())
	{
		SDL_SubmitGPUCommandBuffer(commandBuffer);
		return;
	}

	if (frameCapture == nullptr)
	{
		frameCapture = std::make_unique<FrameCapture>();
	}

	SDL_GPUTexture* const saved = frameCapture->GetTarget(gpuDevice, SDL_GetGPUSwapchainTextureFormat(gpuDevice, sdlWindow), static_cast<int>(swapchainWidth), static_cast<int>(swapchainHeight));

	if (saved != nullptr)
	{
		present(saved, false);
		frameCapture->SubmitAndSave(gpuDevice, commandBuffer, std::move(savedFramePath));
	}
	else
	{
		SDL_SubmitGPUCommandBuffer(commandBuffer);
	}

	savedFramePath.clear();
}
}
