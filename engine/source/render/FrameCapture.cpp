#include "FrameCapture.hpp"

#include "solar/core/Log.hpp"

#include <SDL3/SDL.h>

#include <cstring>
#include <filesystem>
#include <utility>

namespace solar
{
	namespace
	{
		constexpr int writerCount = 2;

		// Pictures waiting to be written before the game waits for them instead
		constexpr size_t mostWaiting = 16;

		constexpr int bytesPerPixel = 4;
	}

	FrameCapture::~FrameCapture()
	{
		{
			const std::scoped_lock lock(mutex);
			isStopping = true;
		}

		changed.notify_all();

		for (std::thread& writer : writers)
		{
			writer.join();
		}
	}

	SDL_GPUTexture* FrameCapture::GetTarget(SDL_GPUDevice* in_gpuDevice, SDL_GPUTextureFormat in_format, int in_width, int in_height)
	{
		if (texture.Get() != nullptr && format == in_format && width == in_width && height == in_height)
		{
			return texture.Get();
		}

		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = in_format;
		info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
		info.width = static_cast<Uint32>(in_width);
		info.height = static_cast<Uint32>(in_height);
		info.layer_count_or_depth = 1;
		info.num_levels = 1;

		SDL_GPUTransferBufferCreateInfo transferInfo{};
		transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		transferInfo.size = static_cast<Uint32>(in_width * in_height * bytesPerPixel);

		texture = GpuHandle<SDL_GPUTexture>(in_gpuDevice, SDL_CreateGPUTexture(in_gpuDevice, &info));
		transfer = GpuHandle<SDL_GPUTransferBuffer>(in_gpuDevice, SDL_CreateGPUTransferBuffer(in_gpuDevice, &transferInfo));

		if (texture.Get() == nullptr || transfer.Get() == nullptr)
		{
			SOLAR_LOG_ERR(RENDER, "Failed to make room to capture a frame: {}", SDL_GetError());
			texture.Reset();
			return nullptr;
		}

		format = in_format;
		width = in_width;
		height = in_height;

		return texture.Get();
	}

	void FrameCapture::SubmitAndSave(SDL_GPUDevice* in_gpuDevice, SDL_GPUCommandBuffer* in_commandBuffer, std::string in_path)
	{
		SDL_GPUTextureRegion source{};
		source.texture = texture.Get();
		source.w = static_cast<Uint32>(width);
		source.h = static_cast<Uint32>(height);
		source.d = 1;

		SDL_GPUTextureTransferInfo destination{};
		destination.transfer_buffer = transfer.Get();

		SDL_GPUCopyPass* const copyPass = SDL_BeginGPUCopyPass(in_commandBuffer);
		SDL_DownloadFromGPUTexture(copyPass, &source, &destination);
		SDL_EndGPUCopyPass(copyPass);

		SDL_GPUFence* const fence = SDL_SubmitGPUCommandBufferAndAcquireFence(in_commandBuffer);

		if (fence == nullptr)
		{
			SOLAR_LOG_ERR(RENDER, "Failed to submit a frame to capture: {}", SDL_GetError());
			return;
		}

		SDL_WaitForGPUFences(in_gpuDevice, true, &fence, 1);
		SDL_ReleaseGPUFence(in_gpuDevice, fence);

		SDL_Surface* const surface = SDL_CreateSurface(width, height, SDL_GetPixelFormatFromGPUTextureFormat(format));
		const void* const mapped = surface != nullptr ? SDL_MapGPUTransferBuffer(in_gpuDevice, transfer.Get(), false) : nullptr;

		if (mapped == nullptr)
		{
			SOLAR_LOG_ERR(RENDER, "Failed to read back a frame: {}", SDL_GetError());
			SDL_DestroySurface(surface);
			return;
		}

		const size_t rowBytes = static_cast<size_t>(width) * bytesPerPixel;

		for (int row = 0; row < height; ++row)
		{
			std::memcpy(static_cast<unsigned char*>(surface->pixels) + row * surface->pitch, static_cast<const unsigned char*>(mapped) + row * rowBytes, rowBytes);
		}

		SDL_UnmapGPUTransferBuffer(in_gpuDevice, transfer.Get());

		while (writers.size() < writerCount)
		{
			writers.emplace_back([this]
			{
				Write();
			});
		}

		{
			std::unique_lock lock(mutex);
			changed.wait(lock, [this]
			{
				return waiting.size() < mostWaiting;
			});
			waiting.push_back({ surface, std::move(in_path) });
		}

		changed.notify_all();
	}

	void FrameCapture::Write()
	{
		while (true)
		{
			Picture picture;

			{
				std::unique_lock lock(mutex);
				changed.wait(lock, [this]
				{
					return isStopping || waiting.empty() == false;
				});

				// Whatever is left is written before stopping
				if (waiting.empty())
				{
					return;
				}

				picture = std::move(waiting.front());
				waiting.pop_front();
			}

			changed.notify_all();

			const std::filesystem::path path = std::string(SDL_GetBasePath()) + picture.path;
			std::error_code error;
			std::filesystem::create_directories(path.parent_path(), error);

			if (SDL_SavePNG(picture.surface, path.string().c_str()) == false)
			{
				SOLAR_LOG_ERR(RENDER, "Failed to save {}: {}", picture.path, SDL_GetError());
			}

			SDL_DestroySurface(picture.surface);
		}
	}
}
