#pragma once

// Included by both the scene shader and the renderer, so the layouts and constants here are written
// once and cannot drift apart. Every member is a float4 because that is the one type both sides lay
// out identically, in a cbuffer and a storage buffer alike, with no packing rules to remember

#ifdef __cplusplus
	#include "solar/core/Math.hpp"

namespace solar::shader
{
	using float4 = Vec4;

	// The one exception to every member being a float4, for whole numbers too large for a float to
	// hold exactly. An int4 is laid out like a float4 on both sides
	using int4 = glm::ivec4;
#endif

	// Voxels per side of a coarse cell. 16 is the measured optimum: 4, 8, 16 and 32 gave roughly
	// 14.5, 10.3, 7.4 and 10.8 ms on the same scene. Too small and the coarse walk costs as much as
	// it saves, too large and a cell holding one voxel still drags the ray through all of it
	static const int coarseCell = 16;

	// Steps the fine walk may take inside one coarse cell. It has to cover the cell's diagonal,
	// which is three cells' worth of axis crossings, so it follows the cell size
	static const int maxFineSteps = 4 * coarseCell;

	// The terrain's units, which world/Block.hpp also defines. The renderer checks the two agree
	static const int voxelsPerMetre = 40;
	static const int blockVoxels = 10;
	static const int chunkBlocks = 32;

	// How many chunks the GPU holds along each axis. A chunk lives in the slot its coordinate wraps
	// to, so the resident area can follow the camera by rewriting slots rather than moving them
	static const int terrainSlotsX = 16;
	static const int terrainSlotsY = 4;
	static const int terrainSlotsZ = 16;

	// Block patterns per row and per column of the pattern library, which stacks them in 3D rather
	// than along one axis so it never runs into a texture's depth limit
	static const int patternTiles = 16;

	// Colours each pattern has to itself in the block colour buffer, so a pattern's own material
	// index picks its colour directly
	static const int patternColours = 256;

	// A block as the GPU holds it, which is not the world's format: the renderer resolves each block's
	// type and variant to the exact pattern it is drawn with when its chunk is uploaded, so the shader
	// never has to. The low 16 bits are the pattern plus one, so 0 stays air, then the orientation.
	// An air block's top 8 bits hold its distance to the nearest solid block instead, counted in
	// blocks along whichever axis is furthest (so 1 means a solid block touches it, even at a corner)
	static const int gpuBlockPatternMask = 0xFFFF;
	static const int gpuBlockOrientationShift = 16;
	static const int gpuBlockDistanceShift = 24;

	// The box of blocks around the player that says what the camera sees through, one byte each. The low
	// 4 bits are how far the block has faded, then 3 bits for how well the player sees into it, then
	// one for air with something over it
	static const int seeThroughSizeX = 128;
	static const int seeThroughSizeY = 64;
	static const int seeThroughSizeZ = 128;
	static const int seeThroughFadeMask = 15;
	static const int seeThroughSeenShift = 4;
	static const int seeThroughSeenMask = 7;
	static const int seeThroughCoveredShift = 7;

	// One entry per uploaded model, in a storage buffer rebuilt alongside the atlas
	struct ModelData
	{
		float4 offset; // xyz atlas offset in voxels, w voxel size in metres
		float4 size; // xyz size in voxels
		float4 coarse; // xyz coarse atlas offset in cells, w voxels per cell
	};

	// One entry per instance, in a storage buffer refilled every frame nearest first
	struct InstanceData
	{
		float4 transform; // xyz position in metres, w model index
		float4 rotation; // x sine of yaw, y cosine of yaw, z scale

		// A world-space sphere around the instance's box, so a ray that misses it can be turned
		// away before paying for the rotation into local space and the box test's divides
		float4 sphere; // xyz centre in metres, w radius
	};

	// The storage buffers are sized for capacity rather than for what is in them, so how much is
	// in use travels here. This is also the cheap place for any other per-frame scene value
	struct SceneConstants
	{
		float4 counts; // x instance count, y terrain on

		// Every position the shader sees is measured from the corner of the chunk the camera is in, so
		// floats stay small however far out the camera goes. Adding this back gives exact world blocks
		int4 originChunk; // xyz

		// The lowest chunk of the resident area, in world chunks
		int4 terrainMin; // xyz

		// Everything fades into the sky towards the edge of the loaded terrain, so the edge is never
		// seen. xy the middle of it in x and z, measured like every other position, z the distance out
		// where the fade starts and w where it is complete
		float4 terrainFade;

		// The lowest block of the see-through box, measured from the origin chunk
		int4 seeThroughMin; // xyz, w on
		float4 seeThrough; // x opacity of a faded surface, y height of the player's ceiling in metres
	};

#ifdef __cplusplus
}
#endif
