#pragma once

// How the scene is laid out on the GPU, and following a ray through it. Scene.frag.hlsl lights what the rays find

#include "Cutaway.hlsli"
#include "SceneShared.hlsli"

cbuffer CameraData : register(b0, space3)
{
	float4 positionAndScale; // xyz camera position, w tan(fovY/2)
	float4 rightAndAspect; // xyz camera right, w width/height
	float4 up;
	float4 forward;
	float4 shadingA; // x normal radius, y normal fade, z axis tint, w smooth normals on
	float4 shadingB; // x concavity guard, y pixel angle at unit distance, z shadows on, w occlusion on
	float4 shadingC; // x heatmap mode (0 off, 1 steps, 2 voxel reads), y count at the top of the ramp, zw how far off the middle of the pixel to aim
};

cbuffer PaletteData : register(b1, space3)
{
	float4 paletteColours[256];
};

// Lights and atmosphere share one buffer because SDL_GPU allows only four per stage
cbuffer EnvironmentData : register(b2, space3)
{
	float4 keyDirection; // xyz unit direction towards the key, w intensity
	float4 keyColour; // xyz linear colour, w terminator wrap
	float4 skyColour; // xyz linear colour, w intensity
	float4 groundColour; // xyz linear colour, w intensity
	float4 ambientSettings; // x occlusion floor, y shadow range, z occlusion bounce, w shadow skip

	float4 skyHorizon; // xyz linear colour, w fog density
	float4 skyZenith; // xyz linear colour, w ground tile size in metres
	float4 groundLight; // xyz linear colour, w ground plane on
	float4 groundDark; // xyz linear colour
};

cbuffer SceneData : register(b3, space3)
{
	SceneConstants scene;
};

Texture3D<uint> voxels : register(t0, space2);

// One texel per cell of voxels, non-zero if anything in that cell is solid. Lets a ray
// cross empty space a cell at a time instead of a voxel at a time
Texture3D<uint> coarseVoxels : register(t1, space2);

// Every block type's 10 cubed voxels, tiled in 3D. A voxel's value is a material index into that
// pattern's own run of blockColours
Texture3D<uint> blockPatterns : register(t2, space2);

// The resident terrain, one block entry per texel. A block lives at its world position wrapped to the
// texture's size, so the area held can follow the camera by rewriting slots
Texture3D<uint> terrainBlocks : register(t3, space2);

// What is cut away around the player, as SceneShared.hlsli describes. Every layer of both maps, one above another
Texture3D<uint> cutawayColumns : register(t4, space2);

// How light every block around the player is, for both maps
Texture3D<uint> roomLight : register(t5, space2);

// How far each tile of the screen can be crossed from the camera before anything could be met, in metres
Texture2D<float> beams : register(t6, space2);

// How high up anything could stand between the sun and each of its tiles, in blocks from the corner of the origin chunk
Texture2D<float> sunBeams : register(t7, space2);

// SDL_GPU puts a fragment shader's storage buffers after its storage textures in the same set, so
// these follow the volumes. Sized by the renderer, so nothing here bounds how many there are
StructuredBuffer<ModelData> modelData : register(t8, space2);
StructuredBuffer<InstanceData> instanceData : register(t9, space2);
StructuredBuffer<float4> blockColours : register(t10, space2);

// Two things that every part of the shader needs, in one number because anything kept takes a register all the way through.
// A static global is private to each pixel, so changing it needs no atomics.
//
// The top bits are how faded something can be and still be there for this pixel, whether that is for what it shows or for
// the shadows on that. The rest is what the pixel has cost so far, for the heatmap view, with only one of the two kinds
// counted at a time
static uint pixelState = 0;
static const int pixelFadeShift = 28;

void CountStep()
{
	pixelState += shadingC.x < 1.5f ? 1u : 0u;
}

void CountRead()
{
	pixelState += shadingC.x < 1.5f ? 0u : 1u;
}

uint GetCount()
{
	return pixelState & ((1u << pixelFadeShift) - 1u);
}

bool HasFaded(uint in_fade)
{
	return in_fade > pixelState >> pixelFadeShift;
}

// Only has to be generous enough for the largest model. The fine bound, maxFineSteps, is per coarse
// cell rather than per ray and lives with the cell size it depends on
static const int maxCoarseSteps = 256;

// The terrain walk's bounds. Blocks covers the resident terrain's diagonal, which a ray with no air to
// jump across could need, and voxels covers one block's
static const int maxBlockSteps = (terrainSlotsX + terrainSlotsY + terrainSlotsZ) * chunkBlocks + 4;
static const int maxBlockVoxelSteps = 3 * blockVoxels + 4;

// Metres past where a cut ends that a ray is taken up again, so rounding cannot put it back in what was cut
static const float cutBias = 0.0005f;

static const int3 terrainSlots = int3(terrainSlotsX, terrainSlotsY, terrainSlotsZ);
static const float chunkMetres = (float)(chunkBlocks * blockVoxels) / voxelsPerMetre;

struct PSInput
{
	float4 position : SV_Position;
	float2 uv : TEXCOORD0;
};

struct BoxHit
{
	bool hit;
	float tEnter;
	float tExit;

	// Where each axis' near plane was crossed. Kept rather than turned into a normal here,
	// because most boxes are rejected straight after this and would never use it
	float3 nearPlanes;
};

BoxHit IntersectBox(float3 in_origin, float3 in_direction, float3 in_boxMin, float3 in_boxMax)
{
	// A division by a zero direction component gives +-infinity
	// which compares correctly in the min/max below, so parallel rays need no special case
	const float3 inverseDirection = 1.0f / in_direction;

	const float3 t1 = (in_boxMin - in_origin) * inverseDirection;
	const float3 t2 = (in_boxMax - in_origin) * inverseDirection;

	const float3 tNear = min(t1, t2);
	const float3 tFar = max(t1, t2);

	BoxHit result;
	result.tEnter = max(max(tNear.x, tNear.y), tNear.z);
	result.tExit = min(min(tFar.x, tFar.y), tFar.z);
	result.hit = result.tExit >= result.tEnter && result.tExit >= 0.0f;
	result.nearPlanes = tNear;

	return result;
}

// The axis whose near plane produced tEnter is the face the ray entered through, which is the
// normal for a voxel that is already solid before the walk takes a step. Worked out only once a
// box has survived every rejection, rather than for every box that is tested
float3 BoxEntryNormal(BoxHit in_box, float3 in_direction)
{
	return -sign(in_direction) * step(in_box.tEnter.xxx, in_box.nearPlanes);
}

// Which pattern a block is drawn with and how it is turned. Worked out once per block, so stepping
// through a block's voxels costs a texture read each and nothing more
struct BlockPatternRef
{
	bool solid;
	int3 corner; // where the pattern starts in the library
	uint colourBase;

	uint turns;
};

// Every model lives in one 3D texture at its own offset, so a lookup is a local voxel plus that
// offset. The size is the model's own, which is what keeps one model from reading into the next
struct Model
{
	int3 offset;
	int3 size;
	float voxelSize;

	int3 coarseOffset;
	int3 coarseSize;
	float coarseCell;

	// Set for the terrain, which is read through the same functions as a model so ambient occlusion
	// and the smooth normal work on it unchanged
	bool terrain;
};

BlockPatternRef NoPattern()
{
	BlockPatternRef result;
	result.solid = false;
	result.corner = int3(0, 0, 0);
	result.colourBase = 0;
	result.turns = 0;

	return result;
}

Model GetModel(int in_index)
{
	Model model;
	const ModelData data = modelData[in_index];

	model.offset = (int3)data.offset.xyz;
	model.size = (int3)data.size.xyz;
	model.voxelSize = data.offset.w;
	model.coarseOffset = (int3)data.coarse.xyz;
	model.coarseCell = data.coarse.w;
	model.terrain = false;

	// Derived rather than passed, so there is one less number to keep in step with the renderer
	const int cell = (int)model.coarseCell;
	model.coarseSize = (model.size + cell - 1) / cell;

	return model;
}

struct Instance
{
	float3 position;
	float sinYaw;
	float cosYaw;
	float scale;
	int model;

	// The bits in SceneShared.hlsli
	uint flags;
};

Instance GetInstance(int in_index)
{
	Instance instance;
	const InstanceData data = instanceData[in_index];

	instance.position = data.transform.xyz;
	instance.model = (int)data.transform.w;
	instance.sinYaw = data.rotation.x;
	instance.cosYaw = data.rotation.y;
	instance.scale = data.rotation.z;
	instance.flags = (uint)data.rotation.w;

	return instance;
}

// The inverse of a yaw rotation is the same rotation with the sine negated, so one pair of
// functions covers both directions
float3 WorldToLocal(Instance in_instance, float3 in_direction)
{
	return float3(
		in_instance.cosYaw * in_direction.x - in_instance.sinYaw * in_direction.z,
		in_direction.y,
		in_instance.sinYaw * in_direction.x + in_instance.cosYaw * in_direction.z
	);
}

float3 LocalToWorld(Instance in_instance, float3 in_direction)
{
	return float3(
		in_instance.cosYaw * in_direction.x + in_instance.sinYaw * in_direction.z,
		in_direction.y,
		-in_instance.sinYaw * in_direction.x + in_instance.cosYaw * in_direction.z
	);
}

// The terrain as a model: world sized voxels, no offset and no box, since it is read through the
// resident blocks rather than the atlas
Model TerrainModel()
{
	Model model;
	model.offset = int3(0, 0, 0);
	model.size = int3(0, 0, 0);
	model.voxelSize = 1.0f / voxelsPerMetre;
	model.coarseOffset = int3(0, 0, 0);
	model.coarseSize = int3(0, 0, 0);
	model.coarseCell = 1.0f;
	model.terrain = true;

	return model;
}

// The terrain sits in the world unturned and unscaled
Instance TerrainInstance()
{
	Instance instance;
	instance.position = float3(0.0f, 0.0f, 0.0f);
	instance.sinYaw = 0.0f;
	instance.cosYaw = 1.0f;
	instance.scale = 1.0f;
	instance.model = 0;
	instance.flags = 0;

	return instance;
}

// The block a voxel is in, rounding towards negative infinity so voxel -1 is in block -1. Done in
// floats because integer division is slow on a GPU. Measuring from the voxel's centre keeps the result
// at least a fortieth of a block from a whole number, far more than a float's error at these sizes
int3 BlockOfVoxel(int3 in_voxel)
{
	return (int3)floor(((float3)in_voxel + 0.5f) * (1.0f / blockVoxels));
}

// The slot counts are powers of two, which the renderer checks, so wrapping is a mask. In two's
// complement that wraps negative positions correctly too, where % would not
int3 WrapSlot(int3 in_value, int3 in_count)
{
	return in_value & (in_count - 1);
}

// Terrain positions here are measured from the corner of the camera's chunk, which keeps them small.
// Adding the chunk back gives the world position, as whole numbers so it is exact anywhere
int3 ToWorldBlock(int3 in_block)
{
	return in_block + scene.originChunk.xyz * chunkBlocks;
}

// The lowest resident block, measured from the origin chunk
int3 TerrainResidentMin()
{
	return (scene.terrainMin.xyz - scene.originChunk.xyz) * chunkBlocks;
}

// Air outside the resident area
uint TerrainBlock(int3 in_block)
{
	const int3 fromMin = in_block - TerrainResidentMin();

	if (any(fromMin < 0) || any(fromMin >= terrainSlots * chunkBlocks))
	{
		return 0;
	}

	return terrainBlocks.Load(int4(WrapSlot(ToWorldBlock(in_block), terrainSlots * chunkBlocks), 0));
}

// Only the four quarter turns about the vertical are drawn so far, though an entry has room for all 24 orientations
uint GetTurns(uint in_entry)
{
	return (in_entry >> gpuBlockOrientationShift) & 3u;
}

// The renderer has already picked each block's variant and written the pattern it is drawn with into
// the entry, so this is only unpacking
BlockPatternRef GetBlockPattern(uint in_entry)
{
	BlockPatternRef result = NoPattern();

	const uint patternPlusOne = in_entry & (uint)gpuBlockPatternMask;

	if (patternPlusOne == 0)
	{
		return result;
	}

	// On its own because AMD's Windows driver gets the pattern wrong when both are in one condition
	if (HasFaded((in_entry >> gpuBlockFadeShift) & (uint)gpuBlockFadeMask))
	{
		return result;
	}

	const uint pattern = patternPlusOne - 1;

	result.solid = true;
	result.turns = GetTurns(in_entry);
	result.colourBase = pattern * patternColours * patternRuns;
	result.corner = int3(
		pattern % patternTiles,
		(pattern / patternTiles) % patternTiles,
		pattern / (patternTiles * patternTiles)
	) * blockVoxels;

	return result;
}

// One voxel of a block, as an index into blockColours, or 0 for air. The block's quarter turn about
// the vertical is undone here, so a pattern is stored once however its blocks are turned
uint PatternVoxel(BlockPatternRef in_pattern, int3 in_local)
{
	// Clamped because a walk nudged across a block's edge can start one voxel outside it, which would
	// otherwise read the neighbouring pattern in the library
	const int last = blockVoxels - 1;
	const int3 local = clamp(in_local, 0, last);

	const uint turns = in_pattern.turns;
	int3 voxel = local;

	if (turns == 1)
	{
		voxel = int3(local.z, local.y, last - local.x);
	}
	else if (turns == 2)
	{
		voxel = int3(last - local.x, local.y, last - local.z);
	}
	else if (turns == 3)
	{
		voxel = int3(last - local.z, local.y, local.x);
	}

	const uint material = blockPatterns.Load(int4(in_pattern.corner + voxel, 0));

	return material == 0 ? 0 : in_pattern.colourBase + material;
}

uint SampleTerrainVoxel(int3 in_voxel)
{
	const int3 block = BlockOfVoxel(in_voxel);
	const BlockPatternRef pattern = GetBlockPattern(TerrainBlock(block));

	return pattern.solid ? PatternVoxel(pattern, in_voxel - block * blockVoxels) : 0;
}

float3 MaterialColour(Model in_model, uint in_material)
{
	return in_model.terrain ? blockColours[in_material].rgb : paletteColours[in_material].rgb;
}

// 0 is air, and also what out-of-bounds returns: Load outside the texture is
// undefined rather than zero, so the bounds check stays
uint SampleVoxel(Model in_model, int3 in_voxel)
{
	CountRead();

	if (in_model.terrain)
	{
		return SampleTerrainVoxel(in_voxel);
	}

	if (any(in_voxel < 0) || any(in_voxel >= in_model.size))
	{
		return 0;
	}

	return voxels.Load(int4(in_model.offset + in_voxel, 0));
}

uint SampleCoarse(Model in_model, int3 in_cell)
{
	if (any(in_cell < 0) || any(in_cell >= in_model.coarseSize))
	{
		return 0;
	}

	return coarseVoxels.Load(int4(in_model.coarseOffset + in_cell, 0));
}

struct TraceResult
{
	uint material;
	float3 normal;
	float t;
	int3 voxel;
};

// Amanatides and Woo. The cells are whatever unit the caller hands it, which is what lets the
// same walk serve both the coarse grid and the voxels inside it
struct Walk
{
	int3 cell;
	int3 step;
	float3 tMax;
	float3 tDelta;
	float t;
	float3 normal;
};

// in_tDelta is how far along the ray one whole cell is, per axis. It belongs to the ray rather
// than to the cell a walk starts in, so the caller works it out once and hands it over - the fine
// walk is restarted in every occupied cell and used to redo those three divides each time
Walk BeginWalk(float3 in_origin, float3 in_direction, float3 in_tDelta, float in_tStart, float3 in_entryNormal)
{
	// Nudged off the boundary so floor cannot land on the neighbouring cell
	const float start = in_tStart + 0.0001f;
	const float3 entry = in_origin + in_direction * start;

	Walk walk;
	walk.cell = (int3)floor(entry);
	walk.step = (int3)sign(in_direction);
	walk.tDelta = in_tDelta;
	walk.t = in_tStart;
	walk.normal = in_entryNormal;

	const float3 boundary = float3(
		in_direction.x > 0.0f ? walk.cell.x + 1 : walk.cell.x,
		in_direction.y > 0.0f ? walk.cell.y + 1 : walk.cell.y,
		in_direction.z > 0.0f ? walk.cell.z + 1 : walk.cell.z
	);

	walk.tMax = start + (boundary - entry) / in_direction;

	return walk;
}

// A walk standing in a cell already known, rather than one found from a point on the ray. Nothing is
// floored, so stepping out of it with Advance always reaches the next cell, even for a ray that
// barely moves along the axis it leaves by
Walk WalkInCell(float3 in_origin, float3 in_direction, float3 in_tDelta, int3 in_cell, float in_t, float3 in_normal)
{
	Walk walk;
	walk.cell = in_cell;
	walk.step = (int3)sign(in_direction);
	walk.tDelta = in_tDelta;
	walk.t = in_t;
	walk.normal = in_normal;
	walk.tMax = select(in_direction >= 0.0f, (float3)(in_cell + 1) - in_origin, in_origin - (float3)in_cell) * in_tDelta;

	return walk;
}

// A walk that may start in the middle of something solid. The side it came into the first cell by is whichever is
// the furthest along the ray
Walk BeginWalkInside(float3 in_origin, float3 in_direction, float3 in_tDelta, float in_tStart)
{
	Walk walk = BeginWalk(in_origin, in_direction, in_tDelta, in_tStart, float3(0.0f, 0.0f, 0.0f));

	const float3 sides = walk.tMax - in_tDelta;
	walk.normal = -(float3)walk.step * step(max(max(sides.x, sides.y), sides.z).xxx, sides);

	return walk;
}

// Distance at which the ray leaves the cell it is currently in
float WalkExit(Walk in_walk)
{
	return min(min(in_walk.tMax.x, in_walk.tMax.y), in_walk.tMax.z);
}

// The nearest boundary is the axis to cross, and the axis crossed is the face entered through,
// so the normal comes out of the step for free
void Advance(inout Walk io_walk)
{
	CountStep();

	if (io_walk.tMax.x < io_walk.tMax.y && io_walk.tMax.x < io_walk.tMax.z)
	{
		io_walk.t = io_walk.tMax.x;
		io_walk.cell.x += io_walk.step.x;
		io_walk.tMax.x += io_walk.tDelta.x;
		io_walk.normal = float3(-io_walk.step.x, 0.0f, 0.0f);
	}
	else if (io_walk.tMax.y < io_walk.tMax.z)
	{
		io_walk.t = io_walk.tMax.y;
		io_walk.cell.y += io_walk.step.y;
		io_walk.tMax.y += io_walk.tDelta.y;
		io_walk.normal = float3(0.0f, -io_walk.step.y, 0.0f);
	}
	else
	{
		io_walk.t = io_walk.tMax.z;
		io_walk.cell.z += io_walk.step.z;
		io_walk.tMax.z += io_walk.tDelta.z;
		io_walk.normal = float3(0.0f, 0.0f, -io_walk.step.z);
	}
}

// Two levels: walk the coarse grid, and only step voxel by voxel inside a cell that holds
// something. Air is what a voxel ray spends nearly all its time in, so skipping it a cell at a
// time is most of the cost of a trace.
//
// Both levels are the same ray, so t carries between them untouched - the coarse grid is just
// this one divided through by the cell size
TraceResult TraceGrid(Model in_model, float3 in_origin, float3 in_direction, float in_tStart, float in_tEnd, float3 in_entryNormal)
{
	TraceResult result;
	result.material = 0;
	result.normal = in_entryNormal;
	result.t = in_tStart;
	result.voxel = int3(0, 0, 0);

	// One reciprocal rather than six divides, and the coarse grid is just the fine one scaled, so
	// its step length per axis is the fine one multiplied by the cell size
	const float inverseCell = 1.0f / in_model.coarseCell;

	const float3 coarseOrigin = in_origin * inverseCell;
	const float3 coarseDirection = in_direction * inverseCell;

	const float3 fineDelta = 1.0f / abs(in_direction);
	const float3 coarseDelta = fineDelta * in_model.coarseCell;

	Walk coarse = BeginWalk(coarseOrigin, coarseDirection, coarseDelta, in_tStart, in_entryNormal);

	for (int cellStep = 0; cellStep < maxCoarseSteps; ++cellStep)
	{
		if (coarse.t > in_tEnd)
		{
			break;
		}

		const float cellExit = WalkExit(coarse);

		if (SampleCoarse(in_model, coarse.cell) != 0)
		{
			const float fineEnd = min(cellExit, in_tEnd);

			Walk fine = BeginWalk(in_origin, in_direction, fineDelta, max(coarse.t, in_tStart), coarse.normal);

			for (int voxelStep = 0; voxelStep < maxFineSteps; ++voxelStep)
			{
				if (fine.t > fineEnd)
				{
					break;
				}

				result.material = SampleVoxel(in_model, fine.cell);

				if (result.material != 0)
				{
					result.t = fine.t;
					result.normal = fine.normal;
					result.voxel = fine.cell;

					return result;
				}

				Advance(fine);
			}
		}

		Advance(coarse);
	}

	result.material = 0;

	return result;
}

// Two levels: the resident blocks, then the voxels of a block that is not air. Both are the same ray
// in voxel units divided through by the cell size, so t carries between them untouched, as it does in
// TraceGrid.
//
// An air block knows how far it is from the nearest solid one, so rather than cross the empty cube
// around it a block at a time the ray jumps to where it leaves that cube. High above the ground the
// cube is large and shrinks as the ray nears a surface, so a ray reaches the ground in a few jumps.
// That is also what crosses an empty chunk, which needs no level of its own.
//
// in_origin is in metres from the origin chunk's corner, so the voxel coordinates here stay small and
// exact however far the camera is from the world's origin
//
// Only what in_cut leaves of the ray is looked at. Where it takes the ray up again can be inside a block
TraceResult TraceTerrain(float3 in_origin, float3 in_direction, float in_tEnd, CutawayRay in_cut, float in_tStart)
{
	TraceResult result;
	result.material = 0;
	result.normal = float3(0.0f, 1.0f, 0.0f);
	result.t = in_tEnd;
	result.voxel = int3(0, 0, 0);

	// Voxel units, which leave t in metres because the direction is scaled by the same amount
	const float3 origin = in_origin * voxelsPerMetre;
	const float3 direction = in_direction * voxelsPerMetre;

	const float3 boxMin = (float3)(TerrainResidentMin() * blockVoxels);
	float3 boxMax = boxMin + (float3)(terrainSlots * chunkBlocks * blockVoxels);

	// There is only air above the highest block, which spares every ray some steps on its way in or out
	boxMax.y = min(boxMax.y, scene.counts.z * blockVoxels);

	const BoxHit box = IntersectBox(origin, direction, boxMin, boxMax);

	if (box.hit == false || box.tEnter >= in_tEnd)
	{
		return result;
	}

	const float tLast = min(box.tExit, in_tEnd);

	float tStart = max(max(box.tEnter, in_tStart), in_cut.start > 0.0f ? in_cut.start + cutBias : 0.0f);
	float tStop = min(tLast, in_cut.gapStart - cutBias);

	const float3 voxelDelta = 1.0f / abs(direction);
	const float3 blockDelta = voxelDelta * blockVoxels;

	const float3 blockOrigin = origin / blockVoxels;
	const float3 blockDirection = direction / blockVoxels;

	// Up to the gap, then on from the end of it
	for (int part = 0; part < 2; ++part)
	{
		Walk block = BeginWalkInside(blockOrigin, blockDirection, blockDelta, tStart);

		for (int blockStep = 0; blockStep < maxBlockSteps; ++blockStep)
		{
			if (block.t > tStop)
			{
				break;
			}

			const uint entry = TerrainBlock(block.cell);
			const BlockPatternRef pattern = GetBlockPattern(entry);

			if (pattern.solid)
			{
				const float blockExit = min(WalkExit(block), tStop);
				const int3 blockCorner = block.cell * blockVoxels;

				Walk voxel = BeginWalk(origin, direction, voxelDelta, block.t, block.normal);

				for (int voxelStep = 0; voxelStep < maxBlockVoxelSteps; ++voxelStep)
				{
					if (voxel.t > blockExit)
					{
						break;
					}

					const uint material = PatternVoxel(pattern, voxel.cell - blockCorner);

					if (material != 0)
					{
						result.material = material;
						result.t = voxel.t;
						result.normal = voxel.normal;
						result.voxel = voxel.cell;

						return result;
					}

					Advance(voxel);
				}

				// Rebuilt from the block's cell rather than kept alongside the voxels, so only one walk is
				// alive at a time. That is fewer registers, which on a GPU is more pixels in flight. Advance
				// sets the distance and the normal, so neither has to be carried through
				block = WalkInCell(blockOrigin, blockDirection, blockDelta, blockCorner / blockVoxels, 0.0f, float3(0.0f, 0.0f, 0.0f));
				Advance(block);
				continue;
			}

			// Every block within this many of one of air is air too
			const int clear = (int)(entry >> gpuBlockDistanceShift) - 1;

			if (clear <= 0)
			{
				Advance(block);
				continue;
			}

			const float3 lower = (float3)(block.cell - clear);
			const float3 upper = (float3)(block.cell + clear + 1);
			const float3 faces = select(blockDirection >= 0.0f, upper - blockOrigin, blockOrigin - lower) * blockDelta;
			const float leave = min(min(faces.x, faces.y), faces.z);

			// Kept inside the cube on every axis but the one it leaves by. Going by the point alone, a ray that
			// leaves close to an edge could land a block further on, past the face it should have hit, and draw a
			// thin dark line along the edge
			int3 next = clamp((int3)floor(blockOrigin + blockDirection * leave), block.cell - clear, block.cell + clear);
			float3 leaveNormal;

			if (leave == faces.x)
			{
				next.x = block.cell.x + block.step.x * (clear + 1);
				leaveNormal = float3(-block.step.x, 0.0f, 0.0f);
			}
			else if (leave == faces.y)
			{
				next.y = block.cell.y + block.step.y * (clear + 1);
				leaveNormal = float3(0.0f, -block.step.y, 0.0f);
			}
			else
			{
				next.z = block.cell.z + block.step.z * (clear + 1);
				leaveNormal = float3(0.0f, 0.0f, -block.step.z);
			}

			CountStep();
			block = WalkInCell(blockOrigin, blockDirection, blockDelta, next, leave, leaveNormal);
		}

		if (tStop >= tLast)
		{
			break;
		}

		tStart = in_cut.gapEnd + cutBias;
		tStop = tLast;
	}

	return result;
}

// How far everything within a cone is nothing but air, going by how far each block is from the nearest solid one. The cone is
// in_radius wide each side at its start and in_growth wider for every unit along it. Everything is in blocks but for the
// distances along the ray
float FindClearDistance(float3 in_origin, float3 in_direction, float in_radius, float in_growth, float in_end)
{
	const float top = scene.counts.z;
	float t = 0.0f;

	// Nothing is over the highest block, so the first that could be met is where the lowest side of the cone comes down to it
	if (in_origin.y - in_radius > top)
	{
		const float fall = in_direction.y - in_growth;
		t = fall < 0.0f ? (top + in_radius - in_origin.y) / fall : in_end;
	}

	for (int taken = 0; taken < 64 && t < in_end; ++taken)
	{
		const int3 cell = (int3)floor(in_origin + in_direction * t);
		const uint entry = TerrainBlock(cell);

		if ((entry & (uint)gpuBlockPatternMask) != 0 && ((entry >> gpuBlockFadeShift) & (uint)gpuBlockFadeMask) != (uint)blockClear)
		{
			break;
		}

		const int clear = (int)(entry >> gpuBlockDistanceShift) - 1;

		if ((float)clear < in_radius + in_growth * t)
		{
			break;
		}

		// Where either side of the cone first reaches the end of what is clear, on any axis
		const float3 high = in_direction + in_growth;
		const float3 low = in_direction - in_growth;
		const float3 toHigh = select(high > 0.0f, ((float3)(cell + clear + 1) - in_radius - in_origin) / high, in_end);
		const float3 toLow = select(low < 0.0f, ((float3)(cell - clear) + in_radius - in_origin) / low, in_end);
		const float next = min(min(min(toHigh.x, toHigh.y), min(toHigh.z, toLow.x)), min(toLow.y, toLow.z));

		if (next < t + 0.01f)
		{
			break;
		}

		t = next;
	}

	return min(t, in_end);
}

struct SceneHit
{
	bool hit;
	float t;
	uint material;
	float3 gridNormal;
	int instance;

	// The terrain rather than an instance, in which case instance means nothing
	bool terrain;

	// How far away the player is along a camera ray, whatever is in front of them, or cutawayNever
	float playerT;
};

// A sphere around an instance's box, used to turn a ray away before it pays for the rotation
// into local space and the three divides inside IntersectBox. The sphere encloses the box, so a
// miss here is a guaranteed miss there and nothing real is ever culled.
//
// in_direction must be unit length, which both callers satisfy - the camera ray is normalised
// and the key direction is normalised on the CPU
bool MissesInstanceSphere(int in_index, float3 in_origin, float3 in_direction, float in_bestT)
{
	const float4 sphere = instanceData[in_index].sphere;
	const float3 toCentre = sphere.xyz - in_origin;
	const float radius = sphere.w;

	const float along = dot(toCentre, in_direction);

	// The ray cannot meet anything inside this sphere before it reaches along - radius, so if
	// that is already past the nearest hit found so far there is nothing here worth looking at.
	// This is what the nearest-first instance order exists to feed: once the closest instance has
	// been hit, everything behind it leaves by this line
	if (along - radius > in_bestT)
	{
		return true;
	}

	// Where the ray comes nearest the centre, clamped to zero so a sphere behind the origin is
	// measured from the origin rather than from a point behind it
	const float3 nearest = toCentre - in_direction * max(along, 0.0f);

	return dot(nearest, nearest) > radius * radius;
}

// Whether a camera ray could meet an instance, by where it starts on the screen
bool IsInstanceInView(float2 in_uv)
{
	const int2 tile = clamp((int2)(in_uv * float2(viewTilesX, viewTilesY)), 0, int2(viewTilesX, viewTilesY) - 1);

	return ((asuint(scene.viewInstances[tile.y >> 2][tile.y & 3]) >> tile.x) & 1u) != 0;
}

// Whether an instance could be between a point and the sun
bool IsInstanceTowardsSun(float3 in_point)
{
	const int2 tile = (int2)floor(float2(dot(in_point, scene.sunTileX.xyz) + scene.sunTileX.w, dot(in_point, scene.sunTileY.xyz) + scene.sunTileY.w));

	if (any(tile < 0) || any(tile >= sunTiles))
	{
		return false;
	}

	return ((asuint(scene.sunInstances[tile.y >> 2][tile.y & 3]) >> tile.x) & 1u) != 0;
}

// How far up towards the sun there could be any terrain in the way, or in_furthest outside the square of tiles
float GetSunBeam(float3 in_point, float in_furthest)
{
	const int2 tile = (int2)floor(float2(dot(in_point, scene.sunBeamX.xyz) + scene.sunBeamX.w, dot(in_point, scene.sunBeamY.xyz) + scene.sunBeamY.w));

	if (any(tile < 0) || any(tile >= sunBeamTiles))
	{
		return in_furthest;
	}

	return (sunBeams.Load(int3(tile, 0)) * ((float)blockVoxels / voxelsPerMetre) - in_point.y) / keyDirection.y;
}

struct InstanceHit
{
	bool hit;
	float t;
	uint material;
	float3 gridNormal;
	uint flags;
};

// Where a ray first meets one instance, if that is nearer than in_furthest
InstanceHit TraceInstance(int in_index, float3 in_origin, float3 in_direction, float in_furthest)
{
	const Instance instance = GetInstance(in_index);
	const Model model = GetModel(instance.model);

	InstanceHit result;
	result.hit = false;
	result.t = in_furthest;
	result.material = 0;
	result.gridNormal = float3(0.0f, 1.0f, 0.0f);
	result.flags = instance.flags;

	const float3 localOrigin = WorldToLocal(instance, in_origin - instance.position);
	const float3 localDirection = WorldToLocal(instance, in_direction);

	// Scaling a voxel scales the whole model with it, which is the only thing an instance
	// scale has to mean for a grid of cubes
	const float voxelSize = model.voxelSize * instance.scale;

	// The position places the centre of a model base, so the box is centred on x and z and
	// rises from zero
	const float3 extent = (float3)model.size * voxelSize;
	const float3 boxMin = float3(-extent.x * 0.5f, 0.0f, -extent.z * 0.5f);

	const BoxHit box = IntersectBox(localOrigin, localDirection, boxMin, boxMin + extent);

	// Nothing behind a closer hit can win, so the traversal is skipped entirely
	if (box.hit == false || box.tEnter >= in_furthest)
	{
		return result;
	}

	const float3 gridOrigin = (localOrigin - boxMin) / voxelSize;
	const float3 gridDirection = localDirection / voxelSize;

	const TraceResult hit = TraceGrid(
		model,
		gridOrigin,
		gridDirection,
		max(box.tEnter, 0.0f),
		min(box.tExit, in_furthest),
		BoxEntryNormal(box, localDirection)
	);

	result.hit = hit.material != 0;
	result.t = hit.t;
	result.material = hit.material;
	result.gridNormal = hit.normal;

	return result;
}

// Rotation and translation leave t alone, and so does the uniform scale into voxels, so a
// distance found inside one instance is directly comparable with every other
//
// in_anyHit stops at the first instance that blocks the ray rather than going on to find the
// nearest one. A shadow ray only asks whether anything is in the way, so there is nothing to
// gain from testing the instances behind an occluder it has already found. Only .hit is
// meaningful in that mode - .t is wherever the search happened to stop
//
// Only what in_cut leaves of the ray is looked at, for the terrain, and only between in_terrainStart and in_terrainEnd. An
// instance is drawn if it has the bit in in_view, and fades like a block does. in_uv is where on the screen a camera ray starts
SceneHit TraceScene(float3 in_origin, float3 in_direction, CutawayRay in_cut, float in_terrainStart, float in_terrainEnd, uint in_view, float in_maxDistance, float2 in_uv, bool in_anyHit)
{
	SceneHit result;
	result.hit = false;
	result.t = in_maxDistance;
	result.material = 0;
	result.gridNormal = float3(0.0f, 1.0f, 0.0f);
	result.instance = 0;
	result.terrain = false;
	result.playerT = cutawayNever;

	// First, because the ground covers most of the view, and whatever distance it is hit at turns
	// away every instance behind it before any of them is traversed
	if (scene.counts.y > 0.5f && in_terrainStart < in_terrainEnd)
	{
		const TraceResult terrain = TraceTerrain(in_origin, in_direction, min(result.t, in_terrainEnd), in_cut, in_terrainStart);

		if (terrain.material != 0)
		{
			result.hit = true;
			result.t = terrain.t;
			result.material = terrain.material;
			result.gridNormal = terrain.normal;
			result.terrain = true;

			if (in_anyHit)
			{
				return result;
			}
		}
	}

	// Most rays are nowhere near any of them. Leaving here rather than keeping a list of the ones worth a look
	// takes fewer registers, which matters more than the tests it would save
	if ((in_anyHit ? IsInstanceTowardsSun(in_origin) : IsInstanceInView(in_uv)) == false)
	{
		return result;
	}

	const int instanceCount = (int)scene.counts.x;

	for (int i = 0; i < instanceCount; ++i)
	{
		// Before anything else, because it needs no instance data beyond its own row and most
		// instances are nowhere near any given ray
		const bool isPlayer = in_anyHit == false && i == (int)scene.counts.w;
		const float furthest = isPlayer ? cutawayNever : result.t;

		if (MissesInstanceSphere(i, in_origin, in_direction, furthest))
		{
			continue;
		}

		const InstanceHit hit = TraceInstance(i, in_origin, in_direction, furthest);

		if (isPlayer && hit.hit)
		{
			result.playerT = hit.t;
		}

		if (hit.hit && hit.t < result.t && (hit.flags & in_view) != 0 && HasFaded(hit.flags >> instanceFadeShift) == false)
		{
			result.hit = true;
			result.t = hit.t;
			result.material = hit.material;
			result.gridNormal = hit.gridNormal;
			result.instance = i;
			result.terrain = false;

			// Folded away at compile time, because HLSL inlines and both call sites pass a
			// literal - so the camera ray keeps the full loop and the shadow ray keeps none of it
			if (in_anyHit)
			{
				return result;
			}
		}
	}

	return result;
}

// A ray with nothing cut out of it
CutawayRay WholeRay()
{
	CutawayRay ray;
	ray.start = 0.0f;
	ray.gapStart = cutawayNever;
	ray.gapEnd = cutawayNever;

	return ray;
}

// How far a camera ray looks. It used to borrow the shadow range, which is now a panel setting -
// and at 120 m the near orthographic preset, sitting about 86 m back, had only a few metres of
// margin before the far side of the scene silently vanished. Generous costs almost nothing here,
// because an instance beyond the view is turned away by its sphere and empty space is never walked
static const float viewRange = 1000.0f;

// Negative when the ray never reaches the ground plane. The plane is at a world height of zero, which
// is below the origin chunk's corner by however many chunks up that corner is
float GroundDistance(float3 in_origin, float3 in_direction)
{
	const float distance = (-scene.originChunk.y * chunkMetres - in_origin.y) / in_direction.y;

	return (groundLight.w > 0.5f && in_direction.y < 0.0f && distance > 0.0f) ? distance : -1.0f;
}

// The way a camera ray goes from a place on the screen
float3 CameraRay(float2 in_uv)
{
	float2 ndc;
	ndc.x = in_uv.x * 2.0f - 1.0f;
	ndc.y = 1.0f - in_uv.y * 2.0f;
	ndc += shadingC.zw;

	const float scale = positionAndScale.w;
	const float aspect = rightAndAspect.w;

	return normalize(
		forward.xyz
		+ ndc.x * scale * aspect * rightAndAspect.xyz
		+ ndc.y * scale * up.xyz
	);
}

// Where a pixel comes between 0 and 1 in the order that things change over the screen, spread as evenly as can be
// (interleaved gradient noise, Jimenez)
float GetPixelOrder(float2 in_pixel)
{
	return frac(52.9829189f * frac(dot(in_pixel, float2(0.06711056f, 0.00583715f))));
}
