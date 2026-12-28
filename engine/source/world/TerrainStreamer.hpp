#pragma once

#include "solar/core/DVec3.hpp"
#include "solar/core/Math.hpp"

#include <chrono>
#include <string_view>
#include <vector>

namespace solar
{
	class ModuleRuntime;
	class Renderer;
}

namespace solar::world
{
	class Terrain;

	// Keeps the terrain around one point generated and on the GPU. The renderer holds a fixed box of
	// chunks, and this moves the box to follow the point and fills what came into it nearest first, a
	// few chunks a frame, so the world has no edge and moving never stops to wait for it
	class TerrainStreamer
	{
	public:
		// Moves the box if the focus has strayed from its middle, then generates and uploads chunks until
		// this frame's share of time is spent. in_generator is the module that answers OnGenerateChunk
		void Update(const DVec3& in_focus, std::string_view in_generator, ModuleRuntime& inout_modules, Terrain& inout_terrain, Renderer& inout_renderer);

		// Generates every chunk in the box again, nearest first, as when the generator is rebuilt. What is
		// on screen stays until each chunk is replaced, so nothing flashes
		void RegenerateAll() { regenerateRequested = true; }

		// For the debug panel
		struct Status
		{
			IVec3 min = { 0, 0, 0 };
			IVec3 size = { 0, 0, 0 };
			int pending = 0;

			// What the box is following, and how far from it in x and z the box is sure to reach
			DVec3 focus = { 0.0, 0.0, 0.0 };
			double loadedRadius = 0.0;

			// How long the box took to fill the last time something came into it
			float lastFillMilliseconds = 0.0f;
		};

		Status GetStatus() const;

	private:
		bool Contains(const IVec3& in_chunk) const;

		// Queues every chunk in the box that is not already waiting
		void QueueBox(const IVec3& in_min, const IVec3& in_size);

		// Moves the box so its middle chunk is in_centre, dropping what left it and queuing what came in
		void MoveTo(const IVec3& in_centre, Terrain& inout_terrain, Renderer& inout_renderer);

		void GenerateAndUpload(std::string_view in_generator, ModuleRuntime& inout_modules, Terrain& inout_terrain, Renderer& inout_renderer);

		bool hasBox = false;
		DVec3 focus = { 0.0, 0.0, 0.0 };
		IVec3 min = { 0, 0, 0 };
		IVec3 size = { 0, 0, 0 };

		// Chunks still to generate, furthest first so the nearest is taken off the back. Sorted again
		// whenever the focus moves to another chunk or more are queued
		std::vector<IVec3> pending;
		IVec3 sortedFor = { 0, 0, 0 };
		bool needsSort = false;

		bool regenerateRequested = false;

		// What uploading a chunk has been costing, for keeping a frame within its budget
		double uploadMilliseconds = 1.0;

		bool isFilling = false;

		// Set while the whole box is waiting, which gets a larger share of each frame
		bool isFillingAll = false;
		std::chrono::steady_clock::time_point fillStart;
		float lastFillMilliseconds = 0.0f;
	};
}
