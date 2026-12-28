#include "solar/render/Renderer.hpp"

#include "CameraData.hpp"
#include "EnvironmentData.hpp"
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

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>
#include <vector>

namespace solar
{
	namespace
	{
		// The height the scene is rendered at on every screen, so a voxel covers the same number of
		// pixels whatever the monitor. The camera covers a fixed vertical angle, so the view is the
		// same size everywhere too. A window shorter than this renders at its own height instead,
		// because scaling down would throw away rendered detail as speckle.
		//
		// This used to be whichever whole-number divisor of the window height came nearest, which kept
		// the upscale exact but rendered a 1080 line screen at 540 lines, where a third more voxels than
		// pixels turned the finest detail into speckle. The present pass now upscales by any ratio
		constexpr int preferredInternalHeight = 720;

		// Float rather than UNORM so lighting is not clamped at 1.0. Without the headroom the
		// three light terms have to sum under one, which forces a weak key and loses the warm
		// highlight exactly where it is strongest. Exposure, tonemap and the sRGB encode all
		// happen in the present pass instead.
		constexpr SDL_GPUTextureFormat sceneFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;

		using shader::coarseCell;

		static_assert(
			sizeof(shader::ModelData) == 48 && sizeof(shader::InstanceData) == 48,
			"Vec4 must be four packed floats, as float4 is in HLSL"
		);

		static_assert(
			shader::voxelsPerMetre == world::voxelsPerMetre && shader::blockVoxels == world::blockVoxels && shader::chunkBlocks == world::chunkBlocks,
			"SceneShared.hlsli and solar/world/Block.hpp disagree on the size of a block or a chunk"
		);

		static_assert(sizeof(shader::SceneConstants) == 96, "SceneConstants must be laid out in whole 16 byte rows, as in HLSL");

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

		// The scratch volumes the distance passes write between them hold a chunk plus the limit on
		// every side, rounded up
		constexpr int distanceScratchSize = 96;

		static_assert(world::chunkBlocks + 4 * blockDistanceLimit <= distanceScratchSize, "A chunk and the limit either side of its neighbourhood must fit in the scratch volumes");

		// The uniforms of one distance pass, as TerrainDistance.hlsli lays them out
		struct DistancePassData
		{
			shader::int4 residentMin;
			shader::int4 dispatchMin;
			shader::int4 dispatchSize;
			shader::int4 scratchMin;
		};

		// The distance passes run in groups of 4 cubed threads
		constexpr int distanceGroupSize = 4;

		// Instances the buffer starts with, before any frame has asked for more
		constexpr int initialInstanceCapacity = 64;

		constexpr bool enableGpuDebug = SOLAR_GPU_VALIDATION_ENABLED;

		// TODO: This will need to change/be ripped out
		//
		// The default should not be picked by this arbitrary order, and this isn't
		// even the place setting the present mode, so the output is a preemptive
		// claim which might not be true
		SDL_GPUPresentMode PickPresentMode(SDL_GPUDevice* in_gpuDevice, SDL_Window* in_sdlWindow)
		{
			bool supportsVsync = SDL_WindowSupportsGPUPresentMode(in_gpuDevice, in_sdlWindow, SDL_GPU_PRESENTMODE_VSYNC);
			bool supportsImmediate = SDL_WindowSupportsGPUPresentMode(in_gpuDevice, in_sdlWindow, SDL_GPU_PRESENTMODE_IMMEDIATE);
			bool supportsMailbox = SDL_WindowSupportsGPUPresentMode(in_gpuDevice, in_sdlWindow, SDL_GPU_PRESENTMODE_MAILBOX);

			SOLAR_LOG_INFO(
				RENDER,
				"Supported GPU Present Modes:"
				"\n\t{}: {}"
				"\n\t{}: {}"
				"\n\t{}: {}",
				"Mailbox", supportsMailbox,
				"Immediate", supportsImmediate,
				"VSync", supportsVsync
			);

			SDL_GPUPresentMode presentMode = SDL_GPU_PRESENTMODE_VSYNC;

			if (supportsMailbox)
			{
				presentMode = SDL_GPU_PRESENTMODE_MAILBOX;
				SOLAR_LOG_INFO(RENDER, "Using Mailbox");
			}
			else if (supportsImmediate)
			{
				presentMode = SDL_GPU_PRESENTMODE_IMMEDIATE;
				SOLAR_LOG_INFO(RENDER, "Using Immediate (might get screen tearing)");
			}
			else
			{
				presentMode = SDL_GPU_PRESENTMODE_VSYNC;
				SOLAR_LOG_INFO(RENDER, "Using Vsync");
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

		GpuHandle<SDL_GPUBuffer> CreateStorageBuffer(SDL_GPUDevice* in_gpuDevice, size_t in_bytes)
		{
			SDL_GPUBufferCreateInfo info{};
			info.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
			info.size = static_cast<Uint32>(in_bytes);

			return GpuHandle<SDL_GPUBuffer>(in_gpuDevice, SDL_CreateGPUBuffer(in_gpuDevice, &info));
		}

		// Doubles rather than fitting exactly, so a scene that keeps growing does not recreate the
		// buffer every frame
		bool EnsureInstanceCapacity(GpuResources& inout_gpu, int in_count)
		{
			if (in_count <= inout_gpu.instanceCapacity)
			{
				return true;
			}

			const int capacity = SDL_max(in_count, SDL_max(inout_gpu.instanceCapacity * 2, initialInstanceCapacity));
			const size_t bytes = static_cast<size_t>(capacity) * sizeof(shader::InstanceData);

			SDL_GPUDevice* const gpuDevice = inout_gpu.device.Get();

			SDL_GPUTransferBufferCreateInfo transferInfo{};
			transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			transferInfo.size = static_cast<Uint32>(bytes);

			GpuHandle<SDL_GPUBuffer> buffer = CreateStorageBuffer(gpuDevice, bytes);
			GpuHandle<SDL_GPUTransferBuffer> transfer(gpuDevice, SDL_CreateGPUTransferBuffer(gpuDevice, &transferInfo));

			if (buffer.Get() == nullptr || transfer.Get() == nullptr)
			{
				SOLAR_LOG_ERR(RENDER, "Failed to make room for {} instances: {}", capacity, SDL_GetError());
				return false;
			}

			inout_gpu.instanceBuffer = std::move(buffer);
			inout_gpu.instanceTransfer = std::move(transfer);
			inout_gpu.instanceCapacity = capacity;

			return true;
		}

		// Each instance reduced to what the shader needs and sorted nearest first. Returns how many
		// there are, which is all of them now that nothing caps the count
		int BuildInstances(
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
				return 0;
			}

			const int lastModel = static_cast<int>(models.size()) - 1;

			for (int index = 0; index < in_instanceCount; ++index)
			{
				const VoxelInstance& instance = in_instances[index];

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

				SortedInstance entry;
				entry.data.transform = Vec4(position, static_cast<float>(model));

				// Taken once here rather than per pixel, which is the only reason the yaw is not
				// simply handed over as an angle
				entry.data.rotation = Vec4(glm::sin(instance.yaw), glm::cos(instance.yaw), scale, 0.0f);

				entry.data.sphere = Vec4(sphereCentre, sphereRadius);
				entry.distance = glm::length(sphereCentre - in_cameraPosition) - sphereRadius;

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

			return static_cast<int>(sorted.size());
		}

		// Through a copy pass, so this has to happen outside any render pass
		[[nodiscard]] bool UploadInstances(GpuResources& inout_gpu, SDL_GPUCommandBuffer* in_commandBuffer, int in_count)
		{
			if (in_count == 0)
			{
				return true;
			}

			if (EnsureInstanceCapacity(inout_gpu, in_count) == false)
			{
				return false;
			}

			SDL_GPUDevice* const gpuDevice = inout_gpu.device.Get();
			const size_t bytes = static_cast<size_t>(in_count) * sizeof(shader::InstanceData);

			shader::InstanceData* const mapped = static_cast<shader::InstanceData*>(
				SDL_MapGPUTransferBuffer(gpuDevice, inout_gpu.instanceTransfer.Get(), true)
			);

			if (mapped == nullptr)
			{
				SOLAR_LOG_ERR(RENDER, "Failed to map the instance transfer buffer: {}", SDL_GetError());
				return false;
			}

			for (int index = 0; index < in_count; ++index)
			{
				mapped[index] = inout_gpu.sortedInstances[index].data;
			}

			SDL_UnmapGPUTransferBuffer(gpuDevice, inout_gpu.instanceTransfer.Get());

			SDL_GPUTransferBufferLocation source{};
			source.transfer_buffer = inout_gpu.instanceTransfer.Get();

			SDL_GPUBufferRegion destination{};
			destination.buffer = inout_gpu.instanceBuffer.Get();
			destination.size = static_cast<Uint32>(bytes);

			// Cycled because the whole region is overwritten, so a frame still reading the old
			// contents is given a buffer of its own rather than being waited on
			SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(in_commandBuffer);
			SDL_UploadToGPUBuffer(copyPass, &source, &destination, true);
			SDL_EndGPUCopyPass(copyPass);

			return true;
		}

		// The part of the view the faded cells can cover. False if that is none of it
		bool GetFadedArea(const SeeThroughView& in_view, const Camera& in_camera, int in_width, int in_height, SDL_Rect& out_area)
		{
			if (glm::any(glm::greaterThanEqual(in_view.fadedMin, in_view.fadedMax)))
			{
				return false;
			}

			constexpr double blockMetres = static_cast<double>(world::blockVoxels) / world::voxelsPerMetre;

			const CameraBasis basis = GetCameraBasis(in_camera);
			const float scale = 0.5f * static_cast<float>(in_height) / glm::tan(in_camera.fovY * 0.5f);
			const Vec2 middle = Vec2(static_cast<float>(in_width), static_cast<float>(in_height)) * 0.5f;

			Vec2 lowest(static_cast<float>(in_width), static_cast<float>(in_height));
			Vec2 highest(0.0f);

			for (int corner = 0; corner < 8; ++corner)
			{
				const IVec3 cell(
					(corner & 1) != 0 ? in_view.fadedMax.x : in_view.fadedMin.x,
					(corner & 2) != 0 ? in_view.fadedMax.y : in_view.fadedMin.y,
					(corner & 4) != 0 ? in_view.fadedMax.z : in_view.fadedMin.z
				);

				const Vec3 from = Vec3(glm::dvec3(in_view.minBlock + glm::i64vec3(cell)) * blockMetres - glm::dvec3(in_camera.position));
				const float depth = glm::dot(from, basis.forward);

				// Beside or behind the camera, where it has no place in the view, so all of it might be covered
				if (depth < 0.1f)
				{
					lowest = Vec2(0.0f);
					highest = middle * 2.0f;
					break;
				}

				const Vec2 point = middle + Vec2(glm::dot(from, basis.right), -glm::dot(from, basis.up)) * (scale / depth);
				lowest = glm::min(lowest, point);
				highest = glm::max(highest, point);
			}

			const glm::ivec2 from = glm::max(glm::ivec2(glm::floor(lowest)) - 1, glm::ivec2(0));
			const glm::ivec2 to = glm::min(glm::ivec2(glm::ceil(highest)) + 1, glm::ivec2(in_width, in_height));

			out_area = { from.x, from.y, to.x - from.x, to.y - from.y };

			return out_area.w > 0 && out_area.h > 0;
		}

		// Only when the cells have changed since the last upload
		[[nodiscard]] bool UploadSeeThrough(GpuResources& inout_gpu, SDL_GPUCommandBuffer* in_commandBuffer, const SeeThroughView& in_view)
		{
			if (in_view.cells == nullptr || in_view.revision == inout_gpu.seeThroughRevision)
			{
				return true;
			}

			SDL_GPUDevice* const gpuDevice = inout_gpu.device.Get();
			constexpr size_t bytes = static_cast<size_t>(shader::seeThroughSizeX) * shader::seeThroughSizeY * shader::seeThroughSizeZ;

			void* const mapped = SDL_MapGPUTransferBuffer(gpuDevice, inout_gpu.seeThroughTransfer.Get(), true);

			if (mapped == nullptr)
			{
				SOLAR_LOG_ERR(RENDER, "Failed to map the see-through transfer buffer: {}", SDL_GetError());
				return false;
			}

			std::memcpy(mapped, in_view.cells, bytes);
			SDL_UnmapGPUTransferBuffer(gpuDevice, inout_gpu.seeThroughTransfer.Get());

			SDL_GPUTextureTransferInfo source{};
			source.transfer_buffer = inout_gpu.seeThroughTransfer.Get();

			SDL_GPUTextureRegion destination{};
			destination.texture = inout_gpu.seeThroughTexture.Get();
			destination.w = shader::seeThroughSizeX;
			destination.h = shader::seeThroughSizeY;
			destination.d = shader::seeThroughSizeZ;

			// Cycled because all of it is replaced, so a frame still being drawn keeps the old one
			SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(in_commandBuffer);
			SDL_UploadToGPUTexture(copyPass, &source, &destination, true);
			SDL_EndGPUCopyPass(copyPass);

			inout_gpu.seeThroughRevision = in_view.revision;

			return true;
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

		// One pass of the terrain distance field, which reads one storage texture and writes another
		GpuHandle<SDL_GPUComputePipeline> LoadDistancePipeline(SDL_GPUDevice* in_gpuDevice, const char* in_path)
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
			info.num_readonly_storage_textures = 1;
			info.num_readwrite_storage_textures = 1;
			info.num_uniform_buffers = 1;
			info.threadcount_x = distanceGroupSize;
			info.threadcount_y = distanceGroupSize;
			info.threadcount_z = distanceGroupSize;

			GpuHandle<SDL_GPUComputePipeline> pipeline(in_gpuDevice, SDL_CreateGPUComputePipeline(in_gpuDevice, &info));

			if (pipeline.Get() == nullptr)
			{
				SOLAR_LOG_ERR(RENDER, "Failed to create the compute pipeline in \"{}\": {}", in_path, SDL_GetError());
			}

			return pipeline;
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

			const char* const distancePaths[] = {
				"shaders/TerrainDistanceX.comp.spv",
				"shaders/TerrainDistanceY.comp.spv",
				"shaders/TerrainDistanceZ.comp.spv",
			};

			for (size_t pass = 0; pass < inout_gpu.distancePipelines.size(); ++pass)
			{
				inout_gpu.distancePipelines[pass] = LoadDistancePipeline(gpuDevice, distancePaths[pass]);

				if (inout_gpu.distancePipelines[pass].Get() == nullptr)
				{
					return false;
				}
			}

			inout_gpu.patternTexture = GpuHandle<SDL_GPUTexture>(gpuDevice, CreateVoxelTexture(gpuDevice, IVec3(world::blockVoxels)));
			inout_gpu.blockColourBuffer = CreateStorageBuffer(gpuDevice, sizeof(Vec4) * shader::patternColours);

			if (inout_gpu.terrainBlockTexture.Get() == nullptr || inout_gpu.patternTexture.Get() == nullptr || inout_gpu.blockColourBuffer.Get() == nullptr)
			{
				SOLAR_LOG_ERR(RENDER, "Failed to create the terrain volumes: {}", SDL_GetError());
				return false;
			}

			const IVec3 seeThroughSize(shader::seeThroughSizeX, shader::seeThroughSizeY, shader::seeThroughSizeZ);

			SDL_GPUTransferBufferCreateInfo seeThroughInfo{};
			seeThroughInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			seeThroughInfo.size = static_cast<Uint32>(seeThroughSize.x * seeThroughSize.y * seeThroughSize.z);

			inout_gpu.seeThroughTexture = GpuHandle<SDL_GPUTexture>(gpuDevice, CreateVoxelTexture(gpuDevice, seeThroughSize));
			inout_gpu.seeThroughTransfer = GpuHandle<SDL_GPUTransferBuffer>(gpuDevice, SDL_CreateGPUTransferBuffer(gpuDevice, &seeThroughInfo));

			if (inout_gpu.seeThroughTexture.Get() == nullptr || inout_gpu.seeThroughTransfer.Get() == nullptr)
			{
				SOLAR_LOG_ERR(RENDER, "Failed to create the see-through volume: {}", SDL_GetError());
				return false;
			}

			inout_gpu.chunkOccupancy.assign(static_cast<size_t>(terrainSlots.x) * terrainSlots.y * terrainSlots.z, 0);
			inout_gpu.patternCount = 0;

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
				transfers.push_back(UploadRegion(gpuDevice, copyPass, inout_gpu.patternTexture.Get(), emptyPattern.data(), emptyPattern.size(), IVec3(0), IVec3(world::blockVoxels)));
				transfers.push_back(UploadBuffer(gpuDevice, copyPass, inout_gpu.blockColourBuffer.Get(), noColours.data(), sizeof(noColours)));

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
		// is also as many as SDL_GPU allows per stage. Five storage textures: the model atlas and its
		// skip volume, the block patterns, the terrain's blocks and what is seen through. Three storage buffers: models,
		// instances and block colours
		//
		// All three ways of drawing the scene are the same shader compiled differently, so they share this
		const auto createScenePipeline = [&](const char* in_path, bool in_blends)
		{
			const GpuHandle<SDL_GPUShader> fragShader = LoadShader(gpuDevice, in_path, SDL_GPU_SHADERSTAGE_FRAGMENT, 4, 5, 0, 3);

			if (fragShader.Get() == nullptr)
			{
				return GpuHandle<SDL_GPUGraphicsPipeline>();
			}

			// These target the offscreen texture, so the colour format is that texture's and not the
			// swapchain's
			SDL_GPUColorTargetDescription sceneTarget{};
			sceneTarget.format = sceneFormat;

			if (in_blends)
			{
				sceneTarget.blend_state.enable_blend = true;
				sceneTarget.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
				sceneTarget.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
				sceneTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
				sceneTarget.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
				sceneTarget.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
				sceneTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			}

			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = vertShader.Get();
			info.fragment_shader = fragShader.Get();
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;

			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;

			info.target_info.color_target_descriptions = &sceneTarget;
			info.target_info.num_color_targets = 1;

			GpuHandle<SDL_GPUGraphicsPipeline> pipeline(gpuDevice, SDL_CreateGPUGraphicsPipeline(gpuDevice, &info));

			if (pipeline.Get() == nullptr)
			{
				SOLAR_LOG_ERR(RENDER, "Failed to create the pipeline for {}: {}", in_path, SDL_GetError());
			}

			return pipeline;
		};

		gpu->graphicsPipeline = createScenePipeline("shaders/Fullscreen.frag.spv", false);
		gpu->sceneBehindPipeline = createScenePipeline("shaders/SceneBehind.frag.spv", false);
		gpu->fadedSurfacesPipeline = createScenePipeline("shaders/FadedSurfaces.frag.spv", true);

		if (gpu->graphicsPipeline.Get() == nullptr || gpu->sceneBehindPipeline.Get() == nullptr || gpu->fadedSurfacesPipeline.Get() == nullptr)
		{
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

		// NEAREST is the whole point: linear filtering would blur the voxel edges
		// the low internal resolution exists to keep crisp.
		SDL_GPUSamplerCreateInfo samplerInfo{};
		samplerInfo.min_filter = SDL_GPU_FILTER_NEAREST;
		samplerInfo.mag_filter = SDL_GPU_FILTER_NEAREST;
		samplerInfo.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
		samplerInfo.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		samplerInfo.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		samplerInfo.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;

		gpu->nearestSampler = GpuHandle<SDL_GPUSampler>(gpuDevice, SDL_CreateGPUSampler(gpuDevice, &samplerInfo));

		if (gpu->nearestSampler.Get() == nullptr)
		{
			SOLAR_LOG_ERR(RENDER, "Failed to create sampler: {}", SDL_GetError());
			return Error::RENDERER_FAILURE;
		}

		// Made now rather than on the first frame, so the scene pass always has a buffer to bind
		if (EnsureInstanceCapacity(*gpu, initialInstanceCapacity) == false)
		{
			return Error::RENDERER_FAILURE;
		}

		if (CreateTerrainVolumes(*gpu) == false)
		{
			return Error::RENDERER_FAILURE;
		}

		SOLAR_LOG_INFO(RENDER, "Initialized renderer");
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

		// One palette serves the whole scene, so each colour a model actually uses is given its own
		// slot in it and the voxel data is remapped to match as it uploads. Counting only the used
		// colours matters because an artist can pick them from anywhere in a model's 256
		std::vector<std::array<uint8_t, voxel::paletteSize>> paletteRemaps(in_count);
		int paletteUsed = 0;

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
				if (materialUsed[material])
				{
					paletteRemaps[index][material] = static_cast<uint8_t>(++paletteUsed);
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

			modelData[index].offset = Vec4(loaded.atlasOffset, loaded.voxelSize);
			modelData[index].size = Vec4(loaded.size, 0.0f);
			modelData[index].coarse = Vec4(loaded.coarseOffset, static_cast<float>(coarseCell));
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

			for (size_t entry = 1; entry < voxel::paletteSize; ++entry)
			{
				if (remap[entry] != 0)
				{
					palette.colours[remap[entry]] = model.palette->colours[entry];
				}
			}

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

		SOLAR_LOG_INFO(
			RENDER,
			"Uploaded {} models into a {}x{}x{} atlas with a {}x{}x{} skip volume, {} palette entries",
			in_count,
			atlasSize.x, atlasSize.y, atlasSize.z,
			coarseAtlasSize.x, coarseAtlasSize.y, coarseAtlasSize.z,
			paletteUsed
		);

		return Error::NONE;
	}

	Error Renderer::SetBlockPatterns(const BlockPattern* in_patterns, int in_patternCount, const BlockLook* in_looks, int in_lookCount)
	{
		SOLAR_ASSERT(gpu != nullptr, "SetBlockPatterns called before Initialize");

		SDL_GPUDevice* const gpuDevice = gpu->device.Get();

		if (in_patterns == nullptr || in_looks == nullptr || in_patternCount <= 0 || in_lookCount <= 0)
		{
			SOLAR_LOG_ERR(RENDER, "Block patterns need at least one pattern and one look");
			return Error::INVALID_DATA;
		}

		const IVec3 patternSize(world::blockVoxels);

		for (int index = 0; index < in_patternCount; ++index)
		{
			const BlockPattern& pattern = in_patterns[index];

			if (pattern.grid == nullptr || pattern.palette == nullptr || pattern.grid->size != patternSize)
			{
				SOLAR_LOG_ERR(RENDER, "Block pattern {} is missing, or is not {} voxels along each side", index, world::blockVoxels);
				return Error::INVALID_DATA;
			}
		}

		// The GPU entry holds the pattern plus one in 16 bits
		if (in_patternCount > shader::gpuBlockPatternMask)
		{
			SOLAR_LOG_ERR(RENDER, "{} block patterns is more than the {} a block entry can name", in_patternCount, shader::gpuBlockPatternMask);
			return Error::INVALID_DATA;
		}

		for (int type = 0; type < in_lookCount; ++type)
		{
			const BlockLook& look = in_looks[type];

			if (look.firstPattern < 0 || look.variantCount < 0 || look.firstPattern + look.variantCount > in_patternCount)
			{
				SOLAR_LOG_ERR(RENDER, "Block type {} names patterns that do not exist", type);
				return Error::INVALID_DATA;
			}
		}

		// Tiled across X first, then Y, then Z, so a handful of patterns makes a small texture and
		// thousands still stay well inside every axis limit
		const int tilesX = SDL_min(in_patternCount, shader::patternTiles);
		const int tilesY = SDL_min((in_patternCount + shader::patternTiles - 1) / shader::patternTiles, shader::patternTiles);
		const int tilesZ = (in_patternCount + shader::patternTiles * shader::patternTiles - 1) / (shader::patternTiles * shader::patternTiles);

		const IVec3 librarySize = IVec3(tilesX, tilesY, tilesZ) * world::blockVoxels;

		std::vector<Vec4> colours(static_cast<size_t>(in_patternCount) * shader::patternColours);

		for (int index = 0; index < in_patternCount; ++index)
		{
			for (int entry = 0; entry < shader::patternColours; ++entry)
			{
				colours[static_cast<size_t>(index) * shader::patternColours + entry] = in_patterns[index].palette->colours[entry];
			}
		}

		// Built beside the old ones and swapped in only once the upload is under way, as models are
		GpuHandle<SDL_GPUTexture> newPatternTexture(gpuDevice, CreateVoxelTexture(gpuDevice, librarySize));
		GpuHandle<SDL_GPUBuffer> newColourBuffer = CreateStorageBuffer(gpuDevice, colours.size() * sizeof(Vec4));

		if (newPatternTexture.Get() == nullptr || newColourBuffer.Get() == nullptr)
		{
			SOLAR_LOG_ERR(RENDER, "Failed to create the block pattern library: {}", SDL_GetError());
			return Error::RENDERER_FAILURE;
		}

		SDL_GPUCommandBuffer* commandBuffer = SDL_AcquireGPUCommandBuffer(gpuDevice);

		if (commandBuffer == nullptr)
		{
			SOLAR_LOG_ERR(RENDER, "Failed to acquire a command buffer for the block patterns: {}", SDL_GetError());
			return Error::RENDERER_FAILURE;
		}

		std::vector<GpuHandle<SDL_GPUTransferBuffer>> transfers;
		SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(commandBuffer);

		for (int index = 0; index < in_patternCount; ++index)
		{
			const IVec3 tile(
				index % shader::patternTiles,
				(index / shader::patternTiles) % shader::patternTiles,
				index / (shader::patternTiles * shader::patternTiles)
			);

			const std::vector<uint8_t>& materials = in_patterns[index].grid->materials;

			transfers.push_back(UploadRegion(
				gpuDevice, copyPass, newPatternTexture.Get(), materials.data(), materials.size(), tile * world::blockVoxels, patternSize
			));
		}

		transfers.push_back(UploadBuffer(gpuDevice, copyPass, newColourBuffer.Get(), colours.data(), colours.size() * sizeof(Vec4)));

		SDL_EndGPUCopyPass(copyPass);
		SDL_SubmitGPUCommandBuffer(commandBuffer);

		for (const GpuHandle<SDL_GPUTransferBuffer>& transfer : transfers)
		{
			if (transfer.Get() == nullptr)
			{
				return Error::RENDERER_FAILURE;
			}
		}

		gpu->patternTexture = std::move(newPatternTexture);
		gpu->blockColourBuffer = std::move(newColourBuffer);
		gpu->blockLooks.assign(in_looks, in_looks + in_lookCount);
		gpu->patternCount = in_patternCount;

		// The resident chunks were resolved against the old patterns, so they are forgotten and have
		// to be sent again
		std::vector<IVec3> resident;
		resident.reserve(static_cast<size_t>(terrainSlots.x) * terrainSlots.y * terrainSlots.z);

		for (int z = 0; z < terrainSlots.z; ++z)
		{
			for (int y = 0; y < terrainSlots.y; ++y)
			{
				for (int x = 0; x < terrainSlots.x; ++x)
				{
					resident.push_back(gpu->terrainMin + IVec3(x, y, z));
				}
			}
		}

		if (FillTerrainChunks(resident, openAir) != Error::NONE)
		{
			return Error::RENDERER_FAILURE;
		}

		SOLAR_LOG_INFO(
			RENDER,
			"Uploaded {} block patterns for {} block types into a {}x{}x{} library",
			in_patternCount, in_lookCount - 1, librarySize.x, librarySize.y, librarySize.z
		);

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

		// A slot holds whichever chunk of the region wraps to it, so it changes hands when that is a
		// different chunk now. Those become air until their chunks arrive, since the shader reads every
		// block a ray crosses and must not draw what used to be there
		std::vector<IVec3> arrived;

		for (int z = 0; z < terrainSlots.z; ++z)
		{
			for (int y = 0; y < terrainSlots.y; ++y)
			{
				for (int x = 0; x < terrainSlots.x; ++x)
				{
					const IVec3 held = oldMin + IVec3(WrapSlot(x - oldMin.x, terrainSlots.x), WrapSlot(y - oldMin.y, terrainSlots.y), WrapSlot(z - oldMin.z, terrainSlots.z));
					const IVec3 holds = in_minChunk + IVec3(WrapSlot(x - in_minChunk.x, terrainSlots.x), WrapSlot(y - in_minChunk.y, terrainSlots.y), WrapSlot(z - in_minChunk.z, terrainSlots.z));

					if (held != holds)
					{
						arrived.push_back(holds);
					}
				}
			}
		}

		// With nothing kept there is nothing solid anywhere, so open air is exact. Otherwise a kept chunk
		// may be solid right beside one that arrived
		const bool keptAny = arrived.size() < static_cast<size_t>(terrainSlots.x) * terrainSlots.y * terrainSlots.z;

		return FillTerrainChunks(arrived, keptAny ? unknownAir : openAir);
	}

	Error Renderer::FillTerrainChunks(const std::vector<IVec3>& in_chunks, uint32_t in_entry)
	{
		if (in_chunks.empty())
		{
			return Error::NONE;
		}

		for (const IVec3& coord : in_chunks)
		{
			const IVec3 slot(WrapSlot(coord.x, terrainSlots.x), WrapSlot(coord.y, terrainSlots.y), WrapSlot(coord.z, terrainSlots.z));
			gpu->chunkOccupancy[static_cast<size_t>((slot.z * terrainSlots.y + slot.y) * terrainSlots.x + slot.x)] = 0;
		}

		SDL_GPUDevice* const gpuDevice = gpu->device.Get();

		// One chunk's worth, copied into every slot
		const std::vector<uint32_t> filled(world::chunkBlockCount, in_entry);
		GpuHandle<SDL_GPUTransferBuffer> transfer = StageBytes(gpuDevice, filled.data(), filled.size() * sizeof(uint32_t));

		if (transfer.Get() == nullptr)
		{
			return Error::RENDERER_FAILURE;
		}

		SDL_GPUCommandBuffer* commandBuffer = SDL_AcquireGPUCommandBuffer(gpuDevice);

		if (commandBuffer == nullptr)
		{
			SOLAR_LOG_ERR(RENDER, "Failed to acquire a command buffer for terrain: {}", SDL_GetError());
			return Error::RENDERER_FAILURE;
		}

		SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(commandBuffer);

		for (const IVec3& coord : in_chunks)
		{
			const IVec3 slot(WrapSlot(coord.x, terrainSlots.x), WrapSlot(coord.y, terrainSlots.y), WrapSlot(coord.z, terrainSlots.z));

			SDL_GPUTextureTransferInfo source{};
			source.transfer_buffer = transfer.Get();

			SDL_GPUTextureRegion destination{};
			destination.texture = gpu->terrainBlockTexture.Get();
			destination.x = static_cast<Uint32>(slot.x * world::chunkBlocks);
			destination.y = static_cast<Uint32>(slot.y * world::chunkBlocks);
			destination.z = static_cast<Uint32>(slot.z * world::chunkBlocks);
			destination.w = world::chunkBlocks;
			destination.h = world::chunkBlocks;
			destination.d = world::chunkBlocks;

			SDL_UploadToGPUTexture(copyPass, &source, &destination, false);
		}

		SDL_EndGPUCopyPass(copyPass);
		SDL_SubmitGPUCommandBuffer(commandBuffer);

		return Error::NONE;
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
			bool occupied = false;

			const int64_t cornerX = static_cast<int64_t>(chunk.coord.x) * world::chunkBlocks;
			const int64_t cornerY = static_cast<int64_t>(chunk.coord.y) * world::chunkBlocks;
			const int64_t cornerZ = static_cast<int64_t>(chunk.coord.z) * world::chunkBlocks;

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

						if (type == world::airBlock || type >= looks.size() || looks[type].variantCount <= 0)
						{
							continue;
						}

						const BlockLook& look = looks[type];
						const uint32_t variant = HashBlock(cornerX + x, cornerY + y, cornerZ + z) % static_cast<uint32_t>(look.variantCount);
						const uint32_t pattern = static_cast<uint32_t>(look.firstPattern) + variant;

						out[blockIndex] = (pattern + 1) | (world::BlockOrientationOf(entry) << shader::gpuBlockOrientationShift);
						occupied = true;
					}
				}
			}

			const IVec3 slot(
				WrapSlot(chunk.coord.x, terrainSlots.x),
				WrapSlot(chunk.coord.y, terrainSlots.y),
				WrapSlot(chunk.coord.z, terrainSlots.z)
			);

			uint8_t& slotOccupied = gpu->chunkOccupancy[static_cast<size_t>((slot.z * terrainSlots.y + slot.y) * terrainSlots.x + slot.x)];

			changed.push_back({ .chunk = fromMin, .reachesNeighbours = occupied || slotOccupied != 0 });
			slotOccupied = occupied ? 1 : 0;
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

		// A block's distance can change as far away as the limit, so it is redone that far around each
		// chunk that changed. The z pass writes that box, the y pass covers the limit further along z for
		// it to read, and the x pass the limit further along y and z
		const IVec3 resident(terrainBlocksX, terrainBlocksY, terrainBlocksZ);
		const IVec3 limitYZ(0, blockDistanceLimit, blockDistanceLimit);
		const IVec3 limitZ(0, 0, blockDistanceLimit);

		DistancePassData data{};
		data.residentMin = shader::int4(gpu->terrainMin * world::chunkBlocks, 0);

		for (const ChangedChunk& changed : in_changedChunks)
		{
			const int reach = changed.reachesNeighbours ? blockDistanceLimit : 0;
			const IVec3 chunkMin = changed.chunk * world::chunkBlocks;
			const IVec3 redoneMin = chunkMin - reach;
			const IVec3 redoneMax = chunkMin + world::chunkBlocks + reach;

			data.scratchMin = shader::int4(chunkMin - 2 * blockDistanceLimit, 0);

			const IVec3 passMin[3] = { redoneMin - limitYZ, redoneMin - limitZ, redoneMin };
			const IVec3 passMax[3] = { redoneMax + limitYZ, redoneMax + limitZ, redoneMax };

			// x writes the first scratch volume, y reads it and writes the second, z reads that and writes
			// the blocks
			SDL_GPUTexture* const reads[3] = { gpu->terrainBlockTexture.Get(), gpu->distanceScratch[0].Get(), gpu->distanceScratch[1].Get() };
			SDL_GPUTexture* const writes[3] = { gpu->distanceScratch[0].Get(), gpu->distanceScratch[1].Get(), gpu->terrainBlockTexture.Get() };

			for (int pass = 0; pass < 3; ++pass)
			{
				const IVec3 low = glm::max(passMin[pass], IVec3(0));
				const IVec3 size = glm::min(passMax[pass], resident) - low;

				data.dispatchMin = shader::int4(low, 0);
				data.dispatchSize = shader::int4(size, 0);

				SDL_GPUStorageTextureReadWriteBinding written{};
				written.texture = writes[pass];

				SDL_GPUComputePass* computePass = SDL_BeginGPUComputePass(commandBuffer, &written, 1, nullptr, 0);

				SDL_BindGPUComputePipeline(computePass, gpu->distancePipelines[static_cast<size_t>(pass)].Get());
				SDL_BindGPUComputeStorageTextures(computePass, 0, &reads[pass], 1);
				SDL_PushGPUComputeUniformData(commandBuffer, 0, &data, sizeof(data));
				SDL_DispatchGPUCompute(
					computePass,
					static_cast<Uint32>((size.x + distanceGroupSize - 1) / distanceGroupSize),
					static_cast<Uint32>((size.y + distanceGroupSize - 1) / distanceGroupSize),
					static_cast<Uint32>((size.z + distanceGroupSize - 1) / distanceGroupSize)
				);

				SDL_EndGPUComputePass(computePass);
			}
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

		if (gpu->sceneTexture.Get() == nullptr)
		{
			SOLAR_LOG_ERR(RENDER, "Failed to create scene texture: {}", SDL_GetError());
			sceneWidth = 0;
			sceneHeight = 0;
			return false;
		}

		sceneWidth = in_width;
		sceneHeight = in_height;

		SOLAR_LOG_INFO(RENDER, "Scene target is {}x{}", sceneWidth, sceneHeight);

		return true;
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
		const int targetHeight = SDL_min(windowHeight, preferredInternalHeight);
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

		int instanceCount = BuildInstances(*gpu, in_instances, in_instanceCount, relativeCamera.position, origin);

		if (UploadInstances(*gpu, commandBuffer, instanceCount) == false)
		{
			instanceCount = 0;
		}

		const bool hasSeeThrough = seeThrough.cells != nullptr && UploadSeeThrough(*gpu, commandBuffer, seeThrough);

		// Pass 1: the scene, at internal resolution.
		{
			SDL_GPUColorTargetInfo target{};
			target.texture = gpu->sceneTexture.Get();

			// The scene shader is a fullscreen triangle that returns a colour on every path, so
			// every texel is written and there is nothing here worth clearing or preserving.
			// If a pass is ever added that does not cover the target, this goes back to a clear -
			// the symptom would be the previous frame showing through rather than a known colour
			target.load_op = SDL_GPU_LOADOP_DONT_CARE;
			target.store_op = SDL_GPU_STOREOP_STORE;

			// Until a scene has uploaded there is no atlas to bind, so the target is cleared and
			// nothing is drawn rather than handing the shader a null texture
			const bool hasScene = gpu->voxelTexture.Get() != nullptr && gpu->coarseTexture.Get() != nullptr && gpu->modelBuffer.Get() != nullptr;

			if (hasScene == false)
			{
				target.clear_color = { 0.0f, 0.0f, 0.0f, 1.0f };
				target.load_op = SDL_GPU_LOADOP_CLEAR;
			}

			SDL_GPURenderPass* scenePass = SDL_BeginGPURenderPass(commandBuffer, &target, 1, nullptr);

			// Aspect from the scene target, not the window: rounding to whole
			// pixels means they differ slightly, and the rays must match what is
			// actually being rendered into.
			const float sceneAspect = static_cast<float>(sceneWidth) / static_cast<float>(sceneHeight);
			const CameraData cameraData = MakeCameraData(relativeCamera, sceneAspect, sceneHeight, shading);

			const EnvironmentData environmentData = MakeEnvironmentData(lights, atmosphere);

			shader::SceneConstants sceneData;
			const bool hasTerrain = std::find(gpu->chunkOccupancy.begin(), gpu->chunkOccupancy.end(), uint8_t{ 1 }) != gpu->chunkOccupancy.end();

			sceneData.counts = Vec4(static_cast<float>(instanceCount), hasTerrain ? 1.0f : 0.0f, 0.0f, 0.0f);
			sceneData.originChunk = shader::int4(originChunk, 0);
			sceneData.terrainMin = shader::int4(gpu->terrainMin, 0);

			// Where it starts is a share of where it ends, so a nearer edge fades sooner too
			const Vec3 fadeCentre = terrainFadeCentre - origin;
			sceneData.terrainFade = Vec4(fadeCentre.x, fadeCentre.z, terrainFadeRadius * 0.7f, terrainFadeRadius);

			const glm::i64vec3 originBlock = glm::i64vec3(originChunk) * static_cast<int64_t>(world::chunkBlocks);
			sceneData.seeThroughMin = shader::int4(IVec3(seeThrough.minBlock - originBlock), hasSeeThrough ? 1 : 0);
			sceneData.seeThrough = Vec4(seeThrough.opacity, seeThrough.ceiling - origin.y, 0.0f, 0.0f);

			SDL_PushGPUFragmentUniformData(commandBuffer, 0, &cameraData, sizeof(cameraData));
			SDL_PushGPUFragmentUniformData(
				commandBuffer, 1, voxelPalette.colours.data(),
				static_cast<Uint32>(voxelPalette.colours.size() * sizeof(Vec4))
			);
			SDL_PushGPUFragmentUniformData(commandBuffer, 2, &environmentData, sizeof(environmentData));
			SDL_PushGPUFragmentUniformData(commandBuffer, 3, &sceneData, sizeof(sceneData));

			if (hasScene)
			{
				SDL_BindGPUGraphicsPipeline(scenePass, hasSeeThrough ? gpu->sceneBehindPipeline.Get() : gpu->graphicsPipeline.Get());
				SDL_GPUTexture* const volumes[] = {
					gpu->voxelTexture.Get(),
					gpu->coarseTexture.Get(),
					gpu->patternTexture.Get(),
					gpu->terrainBlockTexture.Get(),
					gpu->seeThroughTexture.Get(),
				};

				SDL_BindGPUFragmentStorageTextures(scenePass, 0, volumes, 5);

				SDL_GPUBuffer* const buffers[] = {
					gpu->modelBuffer.Get(),
					gpu->instanceBuffer.Get(),
					gpu->blockColourBuffer.Get(),
				};

				SDL_BindGPUFragmentStorageBuffers(scenePass, 0, buffers, 3);
				SDL_DrawGPUPrimitives(scenePass, 3, 1, 0, 0);

				SDL_Rect fadedArea{};

				// The faded surfaces themselves, over only as much of the view as they can cover. Left out of
				// the heatmap, which would be a blend of two counts
				if (hasSeeThrough && shading.heatmap == ShadingSettings::Heatmap::OFF && GetFadedArea(seeThrough, in_camera, sceneWidth, sceneHeight, fadedArea))
				{
					SDL_BindGPUGraphicsPipeline(scenePass, gpu->fadedSurfacesPipeline.Get());
					SDL_BindGPUFragmentStorageTextures(scenePass, 0, volumes, 5);
					SDL_BindGPUFragmentStorageBuffers(scenePass, 0, buffers, 3);
					SDL_SetGPUScissor(scenePass, &fadedArea);
					SDL_DrawGPUPrimitives(scenePass, 3, 1, 0, 0);
				}
			}

			SDL_EndGPURenderPass(scenePass);
		}

		// Pass 2: upscale to the swapchain, then the UI on top at full resolution.
		{
			SDL_GPUColorTargetInfo target{};
			target.texture = swapchainTexture;
			target.clear_color = { 0.0f, 0.0f, 0.0f, 1.0f };
			target.load_op = SDL_GPU_LOADOP_CLEAR;
			target.store_op = SDL_GPU_STOREOP_STORE;

			SDL_GPURenderPass* presentPass = SDL_BeginGPURenderPass(commandBuffer, &target, 1, nullptr);

			SDL_GPUViewport viewport{};
			viewport.w = static_cast<float>(swapchainWidth);
			viewport.h = static_cast<float>(swapchainHeight);
			viewport.min_depth = 0.0f;
			viewport.max_depth = 1.0f;

			SDL_SetGPUViewport(presentPass, &viewport);

			SDL_GPUTextureSamplerBinding binding{};
			binding.texture = gpu->sceneTexture.Get();
			binding.sampler = gpu->nearestSampler.Get();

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

			// The UI is not part of the upscale, so it draws over the whole window.
			SDL_GPUViewport fullViewport{};
			fullViewport.w = static_cast<float>(swapchainWidth);
			fullViewport.h = static_cast<float>(swapchainHeight);
			fullViewport.min_depth = 0.0f;
			fullViewport.max_depth = 1.0f;

			SDL_SetGPUViewport(presentPass, &fullViewport);

			gpu->imGuiLayer.Draw(commandBuffer, presentPass);

			SDL_EndGPURenderPass(presentPass);
		}

		SDL_SubmitGPUCommandBuffer(commandBuffer);
	}
}
