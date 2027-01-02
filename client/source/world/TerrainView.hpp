#pragma once

#include "solar/core/DVec3.hpp"
#include "world/ChunkBox.hpp"

#include <chrono>
#include <cstdint>
#include <vector>

namespace solar
{
class Renderer;
}

namespace solar::world
{
class Terrain;

// The client's half of streaming terrain: puts the chunks the server sends on the GPU. The renderer holds a box of
// chunks, which moves with whatever the server is keeping terrain around, so the world has no edge
class TerrainView
{
public:
	// Whether the renderer can hold such a box. A server that sends one it cannot is not to be believed
	static bool HasRoomFor(const ChunkBox& in_box);

	// The chunks there are from now on. HasRoomFor has to be true of it
	void SetBox(const ChunkBox& in_box, Renderer& inout_renderer);
	const ChunkBox& GetBox() const
	{
		return box;
	}

	// What the terrain should be around, which is where the far edge fades out from
	void SetFocus(const DVec3& in_focus)
	{
		focus = in_focus;
	}

	// Has a chunk that is now in the terrain drawn, once its turn comes. So are the ones around it that have aged where
	// they touch it, as that fades out towards what is next to it.
	void Add(const ChunkCoord& in_chunk, const Terrain& in_terrain, const Renderer& in_renderer);

	// Has every chunk drawn again, for when the renderer has forgotten them.
	void AddAll(const Terrain& in_terrain);

	// How many the server has yet to send
	void SetStillToCome(uint32_t in_count)
	{
		stillToCome = in_count;
	}

	// Hands the renderer as many of the chunks that have arrived as this frame has time for
	void Update(const Terrain& in_terrain, Renderer& inout_renderer);

	struct Status
	{
		ChunkBox box;

		// Chunks not drawn yet, whether or not they have arrived
		int pending = 0;

		// What the terrain should be around, and how far from it in x and z the box is sure to reach
		DVec3 focus = { 0.0, 0.0, 0.0 };
		double loadedRadius = 0.0;

		// The same straight down.
		double loadedDepth = 0.0;

		// False when the box has yet to follow it, as after a jump
		bool isAroundFocus = false;

		// How long the box took to fill the last time something came into it
		float lastFillMilliseconds = 0.0f;

		bool IsComplete() const
		{
			return box.size.x > 0 && isAroundFocus && pending == 0;
		}
	};

	Status GetStatus() const;

private:
	void Upload(const Terrain& in_terrain, Renderer& inout_renderer);

	ChunkBox box;
	DVec3 focus = { 0.0, 0.0, 0.0 };

	// Arrived but not on the GPU, in the order they came
	std::vector<ChunkCoord> waiting;
	uint32_t stillToCome = 0;

	// What uploading a chunk has been costing, for keeping a frame within its budget
	double uploadMilliseconds = 1.0;

	bool isFilling = false;

	// Set while most of the box is missing, which gets a larger share of each frame
	bool isFillingAll = false;
	std::chrono::steady_clock::time_point fillStart;
	float lastFillMilliseconds = 0.0f;
};
}
