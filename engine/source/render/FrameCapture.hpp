#pragma once

#include "GpuResources.hpp"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct SDL_Surface;

namespace solar
{
	// Saves frames as PNG files, for a DevScript. The GPU is waited for with each one, so it is exact rather than fast, and
	// the files are written on threads of their own
	class FrameCapture
	{
	public:
		FrameCapture() = default;
		~FrameCapture();

		FrameCapture(const FrameCapture&) = delete;
		FrameCapture& operator=(const FrameCapture&) = delete;

		// A texture to draw the frame to in place of the window. Null if it could not be made
		SDL_GPUTexture* GetTarget(SDL_GPUDevice* in_gpuDevice, SDL_GPUTextureFormat in_format, int in_width, int in_height);

		// Submits the command buffer that drew to it, and saves what it drew
		void SubmitAndSave(SDL_GPUDevice* in_gpuDevice, SDL_GPUCommandBuffer* in_commandBuffer, std::string in_path);

	private:
		struct Picture
		{
			SDL_Surface* surface = nullptr;
			std::string path;
		};

		void Write();

		GpuHandle<SDL_GPUTexture> texture;
		GpuHandle<SDL_GPUTransferBuffer> transfer;
		SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_INVALID;
		int width = 0;
		int height = 0;

		std::vector<std::thread> writers;
		std::deque<Picture> waiting;
		std::mutex mutex;
		std::condition_variable changed;
		bool isStopping = false;
	};
}
