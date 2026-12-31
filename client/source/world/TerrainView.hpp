#pragma once

#include "solar/core/DVec3.hpp"
#include "world/ChunkLoader.hpp"

#include <chrono>
#include <span>
#include <vector>

namespace solar
{
	class Renderer;
}

namespace solar::world
{
	class Terrain;

	// The client's half of streaming terrain: decides which chunks are needed around one point, and puts
	// them on the GPU as they arrive. The renderer holds a fixed box of chunks, and this moves the box to
	// follow the point, so the world has no edge
	class TerrainView
	{
	public:
		// Moves the box if the focus has strayed from its middle
		void Follow(const DVec3& in_focus, Renderer& inout_renderer);

		// The chunks needed, and the one the focus is in
		const ChunkBox& GetBox() const { return box; }
		const ChunkCoord& GetCentre() const { return centre; }

		// Puts chunks that have arrived in line, then hands the renderer as many as this frame has time for,
		// or a larger share of it if in_isFillingAll. in_stillToCome is how many needed ones have yet to arrive
		void Update(std::span<const ChunkCoord> in_arrived, int in_stillToCome, bool in_isFillingAll, const Terrain& in_terrain, Renderer& inout_renderer);

		struct Status
		{
			ChunkBox box;

			// Chunks not drawn yet, whether or not they have arrived
			int pending = 0;

			// What the box is following, and how far from it in x and z the box is sure to reach
			DVec3 focus = { 0.0, 0.0, 0.0 };
			double loadedRadius = 0.0;

			// How long the box took to fill the last time something came into it
			float lastFillMilliseconds = 0.0f;

			bool IsComplete() const { return box.size.x > 0 && pending == 0; }
		};

		Status GetStatus() const;

	private:
		void Upload(const Terrain& in_terrain, Renderer& inout_renderer);

		ChunkBox box;
		ChunkCoord centre;
		DVec3 focus = { 0.0, 0.0, 0.0 };

		// Arrived but not on the GPU, in the order they came
		std::vector<ChunkCoord> waiting;
		int stillToCome = 0;

		// What uploading a chunk has been costing, for keeping a frame within its budget
		double uploadMilliseconds = 1.0;

		bool isFilling = false;

		// Set while most of the box is missing, which gets a larger share of each frame
		bool isFillingAll = false;
		std::chrono::steady_clock::time_point fillStart;
		float lastFillMilliseconds = 0.0f;
	};
}
