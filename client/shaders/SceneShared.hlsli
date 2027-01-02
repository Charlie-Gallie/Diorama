#pragma once

// Included by both the scene shader and the renderer, so the layouts and constants here are written
// once and cannot drift apart. Every member is a float4 because that is the one type both sides lay
// out identically, in a cbuffer and a storage buffer alike, with no packing rules to remember

#ifdef __cplusplus
	#include "solar/core/Math.hpp"

	#include <cstdint>

namespace solar::shader
{
	using float4 = Vec4;

	// The one exception to every member being a float4, for whole numbers too large for a float to
	// hold exactly. An int4 is laid out like a float4 on both sides
	using int4 = glm::ivec4;
	using uint = uint32_t;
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

	// Colours each group of patterns has to itself in the block colour buffer, so a pattern's own material
	// index picks its colour directly
	static const int patternColours = 256;
	static const int patternsInGroup = 8;

	// Added to the distance the scene leaves in its alpha, in metres, where it hit an instance. Further than
	// the terrain is ever drawn
	static const float instanceDistance = 256.0f;

	// Each group has three runs of that many: the colours themselves, then the average colour of the voxels
	// around each material, then which way the surface around it faces overall. Detail too fine for the
	// screen is drawn with the last two, or it would make patterns of its own
	static const int patternRuns = 3;

	// A block as the GPU holds it, which is not the world's format: the renderer resolves each block's
	// type and variant to the exact pattern it is drawn with when its chunk is uploaded, so the shader
	// never has to. The low 16 bits are the pattern plus one, so 0 is air, then the orientation
	static const int gpuBlockPatternMask = 0xFFFF;
	static const int gpuBlockOrientationShift = 16;

	// Then a bit for each axis, x first, set for air when the blocks touching it on both sides along that axis
	// are air too
	static const int gpuBlockOpenShift = 21;

	// Then how far it has faded away. It is there for a share of the pixels that goes down to none at blockGone, and it
	// keeps its pattern for when it comes back. One more than that is also air to whatever goes by the distances below
	static const int gpuBlockFadeShift = 24;
	static const int gpuBlockFadeMask = 15;
	static const int blockGone = 14;
	static const int blockClear = 15;

	// Then for air, or what is clear, how far it is to the nearest solid block, counted in blocks along whichever axis
	// is furthest (so 1 means a solid block touches it, even at a corner)
	static const int gpuBlockDistanceShift = 28;

	// The uniforms of a compute pass over the resident terrain. Everything but the first is counted from the resident
	// corner, in blocks
	struct TerrainPassConstants
	{
		int4 residentMin; // the world block the resident terrain starts at
		int4 dispatchMin; // the blocks this dispatch covers
		int4 dispatchSize;
		int4 scratchMin; // the block that the first texel of the scratch volumes stands for
		int4 fadeMin; // the first block that is given how far it has faded, and in w where that starts in the buffer
		int4 fadeSize; // how many of them there are, and in w how many numbers a column takes, with four blocks to one
		int4 fill; // in x, the entry to write everywhere
	};

	// Which instances a ray could meet, by where on the screen it starts or where it lies seen from the sun. The buffer of them
	// starts with where each tile's list begins, the screen's tiles first, and a list ends where the next one begins
	static const int viewTilesX = 64;
	static const int viewTilesY = 36;
	static const int sunTiles = 64;
	static const int firstSunTile = viewTilesX * viewTilesY;
	static const int instanceTileCount = firstSunTile + sunTiles * sunTiles;

	// Pixels along each side of a tile of the beam pass, which finds how far every ray in the tile can go through nothing but air
	static const int beamTile = 8;

	// The same from the sun, in tiles this many metres across, over a square of this many of them
	static const float sunBeamTile = 0.25f;
	static const int sunBeamTiles = 256;

	// The room the player is in is kept by column, in maps this many blocks across. There are two of them, what is shown
	// now and what it is changing from, each with these layers. The first two are for a room down in the ground, where
	// Cutaway.hlsli says how they are used, and the last is how it is lit
	static const int cutawaySize = 256;
	static const int cutawayRoomLayer = 0; // the room, if anything is drawn around it
	static const int cutawaySpaceLayer = 1; // the space around that, or the room itself if nothing is
	static const int cutawayLightLayer = 2;
	static const int cutawayLayers = 3;

	// The layers a ray is cut by
	static const int cutawayCutLayers = 2;

	// A column of a space is where it starts, then one past where it ends, in blocks from the corner of the map. Nothing is
	// in it if it ends where it starts
	static const int cutawayHeightMask = 127;
	static const int cutawayHighShift = 7;

	// Then how many columns away the nearest different one is, so a ray can cross the ones between in one step
	static const int cutawayReachShift = 16;
	static const int cutawayReachMask = 63;

	// Then how many away the nearest is that has nothing in it or is one of those below, or 0 for one of them. A ray that
	// is already in the space can go that far whatever the heights
	static const int cutawayClearShift = 22;

	// Then a bit for each side of the space it is on, for a wall or something tall that stands against one: -x, +x, -z and +z
	static const int cutawayWallShift = 28;

	// A column of light has the heights the room is between, in the same bits, then a bit for each side the room ends at, in
	// the same order as above
	static const int cutawayBorderShift = 14;

	// How light every block around the player is, in a volume with y along its first axis, x along its second and z along its
	// third, and one of those after another for each of the two maps. Nothing at all can be seen in a block that is 0, and the
	// rest is out of this many
	static const int roomLightHeight = 64;
	static const int roomLightMask = 63;

	// Then what kind of light that is: from the open sky, that of the room the player is in, or without any sun
	static const int roomLightKindShift = 6;
	static const int roomLightOpen = 0;
	static const int roomLightRoom = 1;
	static const int roomLightCovered = 2;

	// How light the open is while the player is in a room, with their room being 1. What is any darker fades to the dark
	static const float roomLightOutside = 0.7f;

	// Further than anything is drawn, in metres
	static const float cutawayNever = 100000.0f;

	struct CutawayConstants
	{
		int4 corner; // xyz the lowest block of the map from the origin chunk, w a bit for each layer it has

		// The box of each layer that has anything in it, from the corner. The w of the low corner is how many blocks tall what
		// is left of a near wall is, and of the high one where the layer is in the texture
		int4 lows[cutawayCutLayers];
		int4 highs[cutawayCutLayers];
	};

	// The picture of the block the player holds.
	struct HeldBlockConstants
	{
		// The pattern in x, and how many quarter turns it is turned by in y.
		int4 pattern;
	};

	// One entry per uploaded model, in a storage buffer rebuilt alongside the atlas
	struct ModelData
	{
		// Models are stacked along z in the atlas, so the slice each starts at is all it takes to find it
		float4 place; // x first slice of its voxels, y first slice of its coarse cells, w voxel size in metres
		float4 size; // xyz size in voxels
	};

	// Whether an instance is drawn with what is shown now, and with what that is changing from, and whether it is as light
	// as the room the player is in wherever it stands
	static const int instanceInCurrent = 1;
	static const int instanceInLast = 2;
	static const int instanceInRoom = 4;

	// Then how far it has faded away, as for a block
	static const int instanceFadeShift = 3;

	// One entry per instance, in a storage buffer refilled every frame nearest first
	struct InstanceData
	{
		float4 transform; // xyz position in metres, w model index
		float4 rotation; // x sine of yaw, y cosine of yaw, z scale, w the bits below

		// A world-space sphere around the instance's box, so a ray that misses it can be turned
		// away before paying for the rotation into local space and the box test's divides
		float4 sphere; // xyz centre in metres, w radius
	};

	// What the scene needs to know that changes from frame to frame
	struct SceneConstants
	{
		float4 counts; // x nothing, y terrain on, z the block all the terrain is below, from the origin chunk, w the instance that shows through what hides it, or negative

		// Every position the shader sees is measured from the corner of the chunk the camera is in, so
		// floats stay small however far out the camera goes. Adding this back gives exact world blocks
		int4 originChunk; // xyz

		// The lowest chunk of the resident area, in world chunks
		int4 terrainMin; // xyz

		// Everything fades into the sky towards the edge of the loaded terrain, so the edge is never
		// seen. xy the middle of it in x and z, measured like every other position, z the distance out
		// where the fade starts and w where it is complete
		float4 terrainFade;

		// What is cut away around the player underground, then what was before that. In x the share of the screen that has
		// changed over to the first, and in y how strong the line round the room is
		CutawayConstants cutaways[2];
		float4 cutaway;

		// Which tile of the beams from the sun a point is in: the point along xyz, plus w, counted in tiles
		float4 sunBeamX;
		float4 sunBeamY;

		// How much of the screen one pixel of the scene is, in xy
		float4 pixel;

		// Where the light of each block is, for the same two. xyz the corner of the map, w which of the volumes it is, or negative
		// when everything is as light as it is
		int4 litRooms[2];

		// How the light of the room is. x the share of the sun there is, y how near something has to be to cast a shadow, in
		// metres, z how light everything outside the map is
		float4 roomLights[2];

		// Which sun tile a point is in: the point along xyz, plus w, counted in tiles
		float4 sunTileX;
		float4 sunTileY;
	};

#ifdef __cplusplus
}
#endif
