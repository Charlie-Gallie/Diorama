#pragma once

#include "ImGuiLayer.hpp"
#include "SceneShared.hlsli"
#include "solar/core/Math.hpp"
#include "solar/render/CutawayView.hpp"
#include "solar/render/TerrainRendering.hpp"

#include <SDL3/SDL.h>

#include <array>
#include <vector>

namespace solar
{
	inline void ReleaseGpuObject(SDL_GPUDevice* in_device, SDL_GPUTexture* in_texture)
	{
		SDL_ReleaseGPUTexture(in_device, in_texture);
	}
	inline void ReleaseGpuObject(SDL_GPUDevice* in_device, SDL_GPUSampler* in_sampler)
	{
		SDL_ReleaseGPUSampler(in_device, in_sampler);
	}
	inline void ReleaseGpuObject(SDL_GPUDevice* in_device, SDL_GPUShader* in_shader)
	{
		SDL_ReleaseGPUShader(in_device, in_shader);
	}
	inline void ReleaseGpuObject(SDL_GPUDevice* in_device, SDL_GPUGraphicsPipeline* in_pipeline)
	{
		SDL_ReleaseGPUGraphicsPipeline(in_device, in_pipeline);
	}
	inline void ReleaseGpuObject(SDL_GPUDevice* in_device, SDL_GPUComputePipeline* in_pipeline)
	{
		SDL_ReleaseGPUComputePipeline(in_device, in_pipeline);
	}
	inline void ReleaseGpuObject(SDL_GPUDevice* in_device, SDL_GPUTransferBuffer* in_buffer)
	{
		SDL_ReleaseGPUTransferBuffer(in_device, in_buffer);
	}
	inline void ReleaseGpuObject(SDL_GPUDevice* in_device, SDL_GPUBuffer* in_buffer)
	{
		SDL_ReleaseGPUBuffer(in_device, in_buffer);
	}

	// Owns one SDL_GPU object and releases it through the device that made it, so no path out of
	// a function has to remember to
	template <typename T>
	class GpuHandle
	{
	public:
		GpuHandle() = default;

		GpuHandle(SDL_GPUDevice* in_device, T* in_handle) :
			device(in_device),
			handle(in_handle)
		{
		}

		~GpuHandle() { Reset(); }

		GpuHandle(const GpuHandle&) = delete;
		GpuHandle& operator=(const GpuHandle&) = delete;

		GpuHandle(GpuHandle&& in_other) noexcept :
			device(in_other.device),
			handle(in_other.handle)
		{
			in_other.handle = nullptr;
		}

		GpuHandle& operator=(GpuHandle&& in_other) noexcept
		{
			if (this != &in_other)
			{
				Reset();

				device = in_other.device;
				handle = in_other.handle;

				in_other.handle = nullptr;
			}

			return *this;
		}

		// SDL defers the release until the GPU has finished with the object, so this is safe while
		// a frame that uses it is still in flight
		void Reset()
		{
			if (handle != nullptr)
			{
				ReleaseGpuObject(device, handle);
				handle = nullptr;
			}
		}

		T* Get() const { return handle; }

	private:
		SDL_GPUDevice* device = nullptr;
		T* handle = nullptr;
	};

	// Owns the device and, once claimed, the window's swapchain, which has to be given back before
	// the device goes
	class GpuDevice
	{
	public:
		GpuDevice() = default;
		~GpuDevice() { Reset(); }

		GpuDevice(const GpuDevice&) = delete;
		GpuDevice& operator=(const GpuDevice&) = delete;

		GpuDevice(GpuDevice&& in_other) noexcept :
			device(in_other.device),
			claimedWindow(in_other.claimedWindow)
		{
			in_other.device = nullptr;
			in_other.claimedWindow = nullptr;
		}

		GpuDevice& operator=(GpuDevice&& in_other) noexcept
		{
			if (this != &in_other)
			{
				Reset();

				device = in_other.device;
				claimedWindow = in_other.claimedWindow;

				in_other.device = nullptr;
				in_other.claimedWindow = nullptr;
			}

			return *this;
		}

		[[nodiscard]] bool Create(SDL_GPUShaderFormat in_formats, bool in_debug)
		{
			Reset();
			device = SDL_CreateGPUDevice(in_formats, in_debug, nullptr);
			return device != nullptr;
		}

		[[nodiscard]] bool ClaimWindow(SDL_Window* in_window)
		{
			if (SDL_ClaimWindowForGPUDevice(device, in_window) == false)
			{
				return false;
			}

			claimedWindow = in_window;
			return true;
		}

		void Reset()
		{
			if (claimedWindow != nullptr)
			{
				SDL_ReleaseWindowFromGPUDevice(device, claimedWindow);
				claimedWindow = nullptr;
			}

			if (device != nullptr)
			{
				SDL_DestroyGPUDevice(device);
				device = nullptr;
			}
		}

		SDL_GPUDevice* Get() const { return device; }
		SDL_Window* GetClaimedWindow() const { return claimedWindow; }

	private:
		SDL_GPUDevice* device = nullptr;
		SDL_Window* claimedWindow = nullptr;
	};

	// Where one model sits inside the shared atlas, and how big its voxels are. The only place world
	// scale lives on this side
	struct LoadedModel
	{
		IVec3 atlasOffset = { 0, 0, 0 };
		IVec3 size = { 0, 0, 0 };
		float voxelSize = 0.0f;

		IVec3 coarseOffset = { 0, 0, 0 };
		IVec3 coarseSize = { 0, 0, 0 };
	};

	// An instance as the shader wants it, plus how near it is to the camera for the sort
	struct SortedInstance
	{
		shader::InstanceData data;

		// To the nearest point on the bounding sphere, so a large instance whose centre is far away
		// still sorts by the part of it the camera can actually reach first
		float distance = 0.0f;

		bool showsThrough = false;
	};

	// A buffer that is filled again every frame. Grown when a frame needs more than fits and never shrunk
	struct FrameBuffer
	{
		GpuHandle<SDL_GPUBuffer> buffer;
		GpuHandle<SDL_GPUTransferBuffer> transfer;
		size_t capacity = 0; // in bytes
	};

	// The tiles that rays which could meet an instance start in, up to and including the last. There are none if that is before the first
	struct InstanceReach
	{
		glm::ivec2 viewFirst = { 0, 0 };
		glm::ivec2 viewLast = { -1, -1 };
		glm::ivec2 sunFirst = { 0, 0 };
		glm::ivec2 sunLast = { -1, -1 };
	};

	// Everything the beams from the sun depend on
	struct SunBeamSource
	{
		Vec3 sunDirection = { 0.0f, 0.0f, 0.0f };
		Vec4 tileX = { 0.0f, 0.0f, 0.0f, 0.0f };
		Vec4 tileY = { 0.0f, 0.0f, 0.0f, 0.0f };
		IVec3 originChunk = { 0, 0, 0 };
		IVec3 terrainMin = { 0, 0, 0 };
		int terrainTop = 0;
		uint64_t terrainRevision = 0;

		bool operator==(const SunBeamSource&) const = default;
	};

	// Everything the renderer holds on the GPU. Members are destroyed in reverse order, so the
	// device is declared first to outlive everything made from it, and ImGui last so it shuts
	// down while the device it draws with still exists
	struct GpuResources
	{
		GpuDevice device;

		GpuHandle<SDL_GPUGraphicsPipeline> beamPipeline;
		GpuHandle<SDL_GPUGraphicsPipeline> sunBeamPipeline;
		GpuHandle<SDL_GPUGraphicsPipeline> scenePipeline;
		GpuHandle<SDL_GPUGraphicsPipeline> blendPipeline;
		GpuHandle<SDL_GPUGraphicsPipeline> presentPipeline;

		// The scene renders here at a fixed internal height, then is upscaled to the window by the present pass
		GpuHandle<SDL_GPUTexture> sceneTexture;

		// How far each tile of the scene can be crossed before anything could be met
		GpuHandle<SDL_GPUTexture> beamTexture;

		// The same from the sun, and what it was last worked out from
		GpuHandle<SDL_GPUTexture> sunBeamTexture;
		SunBeamSource sunBeamSource;
		GpuHandle<SDL_GPUSampler> sceneSampler;

		// The scene blended with the frames before. Each frame reads one and writes the other
		std::array<GpuHandle<SDL_GPUTexture>, 2> blendedTextures;

		// Every model shares one 3D texture, so a scene draws from a single binding. The coarse
		// texture is the same thing one cell per block of voxels, for skipping empty space
		GpuHandle<SDL_GPUTexture> voxelTexture;
		GpuHandle<SDL_GPUTexture> coarseTexture;

		// Describes the atlas, so it is rebuilt with it and a reload swaps both together
		GpuHandle<SDL_GPUBuffer> modelBuffer;
		std::vector<LoadedModel> loadedModels;

		// Every block type's voxels, tiled in 3D, with each pattern's colours beside them. Replaced
		// whole when the block types change. Which patterns each type uses stays on this side, because
		// a chunk's blocks are resolved to their patterns as they upload
		GpuHandle<SDL_GPUTexture> patternTexture;
		GpuHandle<SDL_GPUBuffer> blockColourBuffer;
		std::vector<BlockLook> blockLooks;
		int patternCount = 0;

		// The resident terrain: one block entry per texel, in slots of a chunk each
		GpuHandle<SDL_GPUTexture> terrainBlockTexture;
		GpuHandle<SDL_GPUComputePipeline> fillPipeline;

		// How far that terrain has faded, as was last applied to it, and the pass that does so with whichever blocks are not how
		// they should be. What was applied before that is kept to compare with and then written over, as both are large
		BlockFades fades;
		BlockFades lastFades;
		GpuHandle<SDL_GPUBuffer> fadeBuffer;
		GpuHandle<SDL_GPUTransferBuffer> fadeTransfer;
		GpuHandle<SDL_GPUComputePipeline> fadePipeline;

		// The room the player is in and how light everything is, as two maps one above the other. Each is uploaded only when it
		// changes
		GpuHandle<SDL_GPUTexture> cutawayTexture;
		GpuHandle<SDL_GPUTransferBuffer> cutawayTransfer;
		GpuHandle<SDL_GPUTexture> roomLightTexture;
		GpuHandle<SDL_GPUTransferBuffer> roomLightTransfer;
		std::array<uint64_t, 2> cutawayRevisions{};

		// The three passes that work out each air block's distance to the nearest solid one, after the
		// block texture has changed, and the two volumes they hand their working between
		std::array<GpuHandle<SDL_GPUComputePipeline>, 3> distancePipelines;
		std::array<GpuHandle<SDL_GPUTexture>, 2> distanceScratch;

		// Kept between uploads of terrain, and cycled as it is mapped so an upload still in flight keeps
		// its copy. Grown when an upload needs more and never shrunk
		GpuHandle<SDL_GPUTransferBuffer> terrainTransfer;
		size_t terrainTransferBytes = 0;

		// How many rows of blocks up from its bottom each slot has anything in, so rays can pass over the air above
		std::vector<uint8_t> chunkTops;
		IVec3 terrainMin = { 0, 0, 0 };

		// Goes up whenever what is solid may have changed
		uint64_t terrainRevision = 1;

		FrameBuffer instances;
		FrameBuffer instanceTiles;

		// Kept between frames so that none of them allocates every frame
		std::vector<SortedInstance> sortedInstances;
		std::vector<InstanceReach> instanceReaches;
		std::vector<uint32_t> tileLists;

		ImGuiLayer imGuiLayer;
	};
}
