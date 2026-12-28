#include "SceneShared.hlsli"

// This is compiled three times. 0 draws the scene as it is. While something around the player has faded, 1
// draws what is behind that and 2 draws the faded surfaces on top. One shader doing both was more than
// twice as slow, faded or not, because it needed so many registers that fewer pixels could be in flight
#ifndef SEE_THROUGH_PASS
	#define SEE_THROUGH_PASS 0
#endif

static const bool passesFaded = SEE_THROUGH_PASS == 1;
static const bool drawsFaded = SEE_THROUGH_PASS == 2;

cbuffer CameraData : register(b0, space3)
{
	float4 positionAndScale; // xyz camera position, w tan(fovY/2)
	float4 rightAndAspect; // xyz camera right, w width/height
	float4 up;
	float4 forward;
	float4 shadingA; // x normal radius, y normal fade, z axis tint, w smooth normals on
	float4 shadingB; // x concavity guard, y pixel angle at unit distance, z shadows on, w occlusion on
	float4 shadingC; // x heatmap mode (0 off, 1 steps, 2 voxel reads), y count at the top of the ramp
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

// What the camera sees through around the player, as SceneShared.hlsli describes
Texture3D<uint> seeThroughCells : register(t4, space2);

// SDL_GPU puts a fragment shader's storage buffers after its storage textures in the same set, so
// these follow the volumes. Sized by the renderer, so nothing here bounds how many there are
StructuredBuffer<ModelData> modelData : register(t5, space2);
StructuredBuffer<InstanceData> instanceData : register(t6, space2);
StructuredBuffer<float4> blockColours : register(t7, space2);

// What this pixel has cost so far, for the heatmap view. A static global is private to each
// pixel, so counting needs no atomics, and it costs an add where it is bumped
static uint traversalSteps = 0;
static uint voxelReads = 0;

// How far the first faded block this pixel looked through had faded
static float passedFade = 0.0f;

// Only has to be generous enough for the largest model. The fine bound, maxFineSteps, is per coarse
// cell rather than per ray and lives with the cell size it depends on
static const int maxCoarseSteps = 256;

// The terrain walk's bounds. Blocks covers the resident terrain's diagonal, which a ray with no air to
// jump across could need, and voxels covers one block's
static const int maxBlockSteps = (terrainSlotsX + terrainSlotsY + terrainSlotsZ) * chunkBlocks + 4;
static const int maxBlockVoxelSteps = 3 * blockVoxels + 4;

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
	uint turns;
	uint colourBase;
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
	result.turns = 0;
	result.colourBase = 0;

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

static const int3 seeThroughSize = int3(seeThroughSizeX, seeThroughSizeY, seeThroughSizeZ);

// Nothing faded and nothing covered outside the box
uint SeeThroughCell(int3 in_block)
{
	const int3 fromMin = in_block - scene.seeThroughMin.xyz;

	if (scene.seeThroughMin.w == 0 || any(fromMin < 0) || any(fromMin >= seeThroughSize))
	{
		return 0;
	}

	return seeThroughCells.Load(int4(fromMin, 0));
}

// How far a cell has faded, from 0 to 1
float CellFade(uint in_cell)
{
	return (float)(in_cell & (uint)seeThroughFadeMask) / seeThroughFadeMask;
}

// How well the player sees into a cell, from 0 to 1
float CellSeen(uint in_cell)
{
	return (float)((in_cell >> seeThroughSeenShift) & (uint)seeThroughSeenMask) / seeThroughSeenMask;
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

	const uint pattern = patternPlusOne - 1;

	result.solid = true;
	result.turns = (in_entry >> gpuBlockOrientationShift) & 3u;
	result.colourBase = pattern * patternColours;
	result.corner = int3(
		pattern % patternTiles,
		(pattern / patternTiles) % patternTiles,
		pattern / (patternTiles * patternTiles)
	) * blockVoxels;

	return result;
}

// One voxel of a block, as an index into blockColours, or 0 for air. The block's quarter turn about
// the vertical is undone here, so a pattern is stored once however its blocks are turned. Only those
// four turns are drawn so far, though the entry has room for all 24
uint PatternVoxel(BlockPatternRef in_pattern, int3 in_local)
{
	// Clamped because a walk nudged across a block's edge can start one voxel outside it, which would
	// otherwise read the neighbouring pattern in the library
	const int last = blockVoxels - 1;
	const int3 local = clamp(in_local, 0, last);

	int3 voxel = local;

	if (in_pattern.turns == 1)
	{
		voxel = int3(local.z, local.y, last - local.x);
	}
	else if (in_pattern.turns == 2)
	{
		voxel = int3(last - local.x, local.y, last - local.z);
	}
	else if (in_pattern.turns == 3)
	{
		voxel = int3(last - local.z, local.y, local.x);
	}

	const uint material = blockPatterns.Load(int4(in_pattern.corner + voxel, 0));

	return material == 0 ? 0 : in_pattern.colourBase + material;
}

int3 BlockOfPoint(float3 in_point)
{
	return (int3)floor(in_point * ((float)voxelsPerMetre / blockVoxels));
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
	++voxelReads;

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

// "Solidity" as a continuous field rather than per voxel
// Trilinear between the eight voxel centres around the point. The gradient of a binary field is a face
// normal, which is what we already have.
float Occupancy(Model in_model, float3 in_point)
{
	// Voxel v covers [v, v+1), so its centre is at v + 0.5
	const float3 shifted = in_point - 0.5f;
	const int3 base = (int3)floor(shifted);
	const float3 fraction = shifted - (float3)base;

	float result = 0.0f;

	[unroll]
	for (int corner = 0; corner < 8; ++corner)
	{
		const int3 offset = int3(corner & 1, (corner >> 1) & 1, (corner >> 2) & 1);
		const float3 weight = lerp(1.0f - fraction, fraction, (float3)offset);

		result += weight.x * weight.y * weight.z * (SampleVoxel(in_model, base + offset) != 0 ? 1.0f : 0.0f);
	}

	return result;
}

// A shading normal that follows the shape a group of voxels describes rather than
// the face the ray happened to enter.
// Basically low voxel density stops using whole faces (if that makes sense? no?)
float3 ShadingNormal(Model in_model, float3 in_point, float3 in_faceNormal, float in_voxelsPerPixel)
{
	// Far away a voxel is smaller than a pixel and its facets are noise which should be removed
	// Close up a voxel is several pixels of actual geometry - so a real face
	// Fading between the two is also what puts the three-axis voxel cue back at exactly the range someone looks for it.
	const float fadeMid = max(shadingA.y, 0.0001f);

	float weight = smoothstep(fadeMid * 0.5f, fadeMid * 1.5f, in_voxelsPerPixel);

	if (weight <= 0.0f)
	{
		return in_faceNormal;
	}

	const float radius = shadingA.x;

	const float xPlus = Occupancy(in_model, in_point + float3(radius, 0.0f, 0.0f));
	const float xMinus = Occupancy(in_model, in_point - float3(radius, 0.0f, 0.0f));
	const float yPlus = Occupancy(in_model, in_point + float3(0.0f, radius, 0.0f));
	const float yMinus = Occupancy(in_model, in_point - float3(0.0f, radius, 0.0f));
	const float zPlus = Occupancy(in_model, in_point + float3(0.0f, 0.0f, radius));
	const float zMinus = Occupancy(in_model, in_point - float3(0.0f, 0.0f, radius));

	// A flat or convex surface has solid on one side only, so the six probes sum to ~1
	// More than that is a concave corner (e.g., floor meeting a wall) where smoothing bleeds
	// one surface into the other and lights a fillet neither has
	const float total = xPlus + xMinus + yPlus + yMinus + zPlus + zMinus;
	const float concavity = saturate((total - 1.2f) / 0.8f);

	weight *= saturate(1.0f - concavity * shadingB.x);

	if (weight <= 0.0f)
	{
		return in_faceNormal;
	}

	const float3 gradient = float3(xPlus - xMinus, yPlus - yMinus, zPlus - zMinus);
	const float magnitude = length(gradient);

	// A uniform neighbourhood (flat face) has no gradient at all.
	// A wall one voxel thick is air on both sides, so there is
	// nothing to measure and the face normal stands
	if (magnitude < 0.0001f)
	{
		return in_faceNormal;
	}

	return normalize(lerp(in_faceNormal, -gradient / magnitude, weight));
}

// Different axis directions have three different lighting values to help show the voxels
// It uses the geometric normal so smoothing doesn't break it.
float AxisTint(float3 in_faceNormal)
{
	// A DDA face normal is axis aligned, so exactly one of these is 1
	return 1.06f * saturate(in_faceNormal.y)
		+ 0.72f * saturate(-in_faceNormal.y)
		+ 0.88f * abs(in_faceNormal.x)
		+ 0.97f * abs(in_faceNormal.z);
}

// Occlusion gathered over a radius measured in voxels rather than per-face, so the darkening
// is wide enough to read at a camera where one voxel is about one pixel.
// Per-voxel corner AO is sub-pixel detail at this density
static const float aoRadius = 12.0f; // voxels
static const int aoDirections = 5;
static const int aoSamples = 4;

// How much of the hemisphere a point can see, and the colour of whatever is blocking the rest.
// Light arriving in a crevice got there by bouncing off its walls, so it carries their colour -
// one bounce of it, gathered for free from samples that were being taken anyway
struct Occlusion
{
	float visibility;
	float3 occluderColour;
};

Occlusion VoxelAmbientOcclusion(Model in_model, float3 in_hitPoint, float3 in_normal)
{
	// Directions within a hemisphere - one straight out, four tilted
	// Enough for a soft result without the variance that would need dithering.
	float3 tangent = abs(in_normal.y) > 0.9f ? float3(1.0f, 0.0f, 0.0f) : float3(0.0f, 1.0f, 0.0f);
	tangent = normalize(tangent - in_normal * dot(tangent, in_normal));

	const float3 bitangent = cross(in_normal, tangent);

	const float3 directions[aoDirections] = {
		in_normal,
		normalize(in_normal * 0.7f + tangent * 0.7f),
		normalize(in_normal * 0.7f - tangent * 0.7f),
		normalize(in_normal * 0.7f + bitangent * 0.7f),
		normalize(in_normal * 0.7f - bitangent * 0.7f)
	};

	float occlusion = 0.0f;

	float3 blocked = float3(0.0f, 0.0f, 0.0f);
	float blockedWeight = 0.0f;

	for (int d = 0; d < aoDirections; ++d)
	{
		for (int s = 0; s < aoSamples; ++s)
		{
			// Samples bunch up near the surface, where occluders matter most
			const float distance = aoRadius * pow((s + 1.0f) / aoSamples, 2.0f);
			const int3 sampleVoxel = (int3)floor(in_hitPoint + in_normal * 0.5f + directions[d] * distance);

			const uint material = SampleVoxel(in_model, sampleVoxel);

			if (material != 0)
			{
				// Nearer occluders darken more, and colour more, which is the same weight
				const float weight = 1.0f - distance / aoRadius;

				occlusion += weight;

				blocked += MaterialColour(in_model, material) * weight;
				blockedWeight += weight;
			}
		}
	}

	const float maximum = aoDirections * aoSamples * 0.5f;

	Occlusion result;
	result.visibility = saturate(1.0f - occlusion / maximum);

	// White where nothing was in the way, so an unoccluded point is left exactly as it was
	result.occluderColour = blockedWeight > 0.0f
		? blocked / blockedWeight
		: float3(1.0f, 1.0f, 1.0f);

	return result;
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

// Distance at which the ray leaves the cell it is currently in
float WalkExit(Walk in_walk)
{
	return min(min(in_walk.tMax.x, in_walk.tMax.y), in_walk.tMax.z);
}

// The nearest boundary is the axis to cross, and the axis crossed is the face entered through,
// so the normal comes out of the step for free
void Advance(inout Walk io_walk)
{
	++traversalSteps;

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
// Anything before in_tStart is passed over, and in_skipFaded passes through every block that has begun
// to fade
TraceResult TraceTerrain(float3 in_origin, float3 in_direction, float in_tStart, float in_tEnd, bool in_skipFaded)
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
	const float3 boxMax = boxMin + (float3)(terrainSlots * chunkBlocks * blockVoxels);

	const BoxHit box = IntersectBox(origin, direction, boxMin, boxMax);

	if (box.hit == false || box.tEnter >= in_tEnd)
	{
		return result;
	}

	const float tStart = max(box.tEnter, in_tStart);
	const float tStop = min(box.tExit, in_tEnd);

	const float3 voxelDelta = 1.0f / abs(direction);
	const float3 blockDelta = voxelDelta * blockVoxels;

	const float3 blockOrigin = origin / blockVoxels;
	const float3 blockDirection = direction / blockVoxels;

	Walk block = BeginWalk(blockOrigin, blockDirection, blockDelta, tStart, BoxEntryNormal(box, direction));

	for (int blockStep = 0; blockStep < maxBlockSteps; ++blockStep)
	{
		if (block.t > tStop)
		{
			break;
		}

		const uint entry = TerrainBlock(block.cell);
		const BlockPatternRef pattern = GetBlockPattern(entry);

		bool isSolid = pattern.solid;

		if (isSolid && in_skipFaded)
		{
			const float fade = CellFade(SeeThroughCell(block.cell));

			isSolid = fade <= 0.0f;
			passedFade = passedFade > 0.0f ? passedFade : fade;
		}

		if (isSolid)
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

		// Every block within clear of this one is air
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

		float3 leaveNormal = float3(0.0f, 0.0f, -block.step.z);

		if (leave == faces.x)
		{
			leaveNormal = float3(-block.step.x, 0.0f, 0.0f);
		}
		else if (leave == faces.y)
		{
			leaveNormal = float3(0.0f, -block.step.y, 0.0f);
		}

		++traversalSteps;
		block = BeginWalk(blockOrigin, blockDirection, blockDelta, leave, leaveNormal);
	}

	return result;
}

struct SceneHit
{
	bool hit;
	float t;
	uint material;
	float3 gridPoint;
	float3 gridNormal;
	int model;
	int instance;

	// The terrain rather than an instance, in which case model and instance mean nothing
	bool terrain;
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

// Rotation and translation leave t alone, and so does the uniform scale into voxels, so a
// distance found inside one instance is directly comparable with every other
//
// in_anyHit stops at the first instance that blocks the ray rather than going on to find the
// nearest one. A shadow ray only asks whether anything is in the way, so there is nothing to
// gain from testing the instances behind an occluder it has already found. Only .hit is
// meaningful in that mode - .t is wherever the search happened to stop
//
// in_terrainStart and in_skipFaded are as for TraceTerrain. Instances never fade
SceneHit TraceScene(float3 in_origin, float3 in_direction, float in_terrainStart, bool in_skipFaded, float in_maxDistance, bool in_anyHit)
{
	SceneHit result;
	result.hit = false;
	result.t = in_maxDistance;
	result.material = 0;
	result.gridPoint = float3(0.0f, 0.0f, 0.0f);
	result.gridNormal = float3(0.0f, 1.0f, 0.0f);
	result.model = 0;
	result.instance = 0;
	result.terrain = false;

	// First, because the ground covers most of the view, and whatever distance it is hit at turns
	// away every instance behind it before any of them is traversed
	if (scene.counts.y > 0.5f)
	{
		const TraceResult terrain = TraceTerrain(in_origin, in_direction, in_terrainStart, result.t, in_skipFaded);

		if (terrain.material != 0)
		{
			result.hit = true;
			result.t = terrain.t;
			result.material = terrain.material;
			result.gridPoint = (in_origin + in_direction * terrain.t) * voxelsPerMetre;
			result.gridNormal = terrain.normal;
			result.terrain = true;

			if (in_anyHit)
			{
				return result;
			}
		}
	}

	const int instanceCount = (int)scene.counts.x;

	for (int i = 0; i < instanceCount; ++i)
	{
		// Before anything else, because it needs no instance data beyond its own row and most
		// instances are nowhere near any given ray
		if (MissesInstanceSphere(i, in_origin, in_direction, result.t))
		{
			continue;
		}

		const Instance instance = GetInstance(i);
		const Model model = GetModel(instance.model);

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
		if (box.hit == false || box.tEnter >= result.t)
		{
			continue;
		}

		const float3 gridOrigin = (localOrigin - boxMin) / voxelSize;
		const float3 gridDirection = localDirection / voxelSize;

		const TraceResult hit = TraceGrid(
			model,
			gridOrigin,
			gridDirection,
			max(box.tEnter, 0.0f),
			min(box.tExit, result.t),
			BoxEntryNormal(box, localDirection)
		);

		if (hit.material != 0 && hit.t < result.t)
		{
			result.hit = true;
			result.t = hit.t;
			result.material = hit.material;
			result.gridPoint = gridOrigin + gridDirection * hit.t;
			result.gridNormal = hit.normal;
			result.model = instance.model;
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

// Offset off the surface so the ray does not immediately strike the voxel it is leaving. Measured
// in metres rather than in voxels, because the instances a shadow ray crosses may each be a
// different density
static const float shadowBias = 0.002f;

// How far a camera ray looks. It used to borrow the shadow range, which is now a panel setting -
// and at 120 m the near orthographic preset, sitting about 86 m back, had only a few metres of
// margin before the far side of the scene silently vanished. Generous costs almost nothing here,
// because an instance beyond the view is turned away by its sphere and empty space is never walked
static const float viewRange = 1000.0f;

// in_reach is how far the light has to travel to get here, for a room lit as if its roof were not there
bool IsInShadow(float3 in_worldPoint, float3 in_worldNormal, float in_reach)
{
	// Started a little way along the ray rather than at the surface, so anything smaller than
	// the skip cannot shadow itself. One ray is a yes or a no, so a feature whose shadow is
	// narrower than a pixel does not shade that pixel a little - it removes the key from it
	// outright. Skipping past keeps the shadows worth having and drops the ones that only
	// stipple the ground
	const float skip = ambientSettings.w;

	const float3 start = in_worldPoint + in_worldNormal * shadowBias + keyDirection.xyz * skip;

	// Range comes from the panel rather than a constant here, because trading shadow distance
	// against frame time is a judgement made by eye. The skip comes out of it so the reach is
	// measured from the surface either way
	return TraceScene(start, keyDirection.xyz, 0.0f, false, max(min(ambientSettings.y, in_reach) - skip, 0.0f), true).hit;
}

// Biased towards the horizon, where nearly all of a visible sky gradient sits
float3 SkyColour(float3 in_direction)
{
	return lerp(skyHorizon.rgb, skyZenith.rgb, pow(saturate(in_direction.y), 0.45f));
}

// Negative when the ray never reaches the ground plane. The plane is at a world height of zero, which
// is below the origin chunk's corner by however many chunks up that corner is
float GroundDistance(float3 in_origin, float3 in_direction)
{
	const float distance = (-scene.originChunk.y * chunkMetres - in_origin.y) / in_direction.y;

	return (groundLight.w > 0.5f && in_direction.y < 0.0f && distance > 0.0f) ? distance : -1.0f;
}

float3 ShadeGround(float3 in_point, float in_distance)
{
	const float2 tile = (in_point.xz + (float2)scene.originChunk.xz * chunkMetres) / skyZenith.w;
	const float checker = frac((floor(tile.x) + floor(tile.y)) * 0.5f) * 2.0f;

	// At grazing angles a tile shrinks below a pixel and the pattern turns into noise, so it
	// dissolves to the average of the two tones before that happens
	const float tilesPerPixel = in_distance * shadingB.y / skyZenith.w;
	const float visible = saturate(1.0f - tilesPerPixel * 4.0f);

	const float3 albedo = lerp(groundDark.rgb, groundLight.rgb, lerp(0.5f, checker, visible));

	const float3 normal = float3(0.0f, 1.0f, 0.0f);
	float diffuse = saturate(keyDirection.y);

	if (diffuse > 0.0f && shadingB.z > 0.5f && IsInShadow(in_point, normal, viewRange))
	{
		diffuse = 0.0f;
	}

	// Facing straight up, so the hemisphere resolves to the sky end of it
	const float3 ambient = skyColour.rgb * skyColour.w;
	const float3 key = keyColour.rgb * keyDirection.w * diffuse;

	return albedo * (key + ambient);
}

// Towards the sky in the direction the ray was travelling rather than towards one fog colour, so
// distant ground meets the horizon instead of ending at it
float3 ApplyFog(float3 in_colour, float in_distance, float3 in_direction)
{
	return lerp(SkyColour(in_direction), in_colour, exp(-in_distance * skyHorizon.w));
}

float3 ShadeVoxel(SceneHit in_hit, float3 in_worldPoint)
{
	// HLSL's conditional operator cannot choose between structs, hence the branch
	Model model = GetModel(in_hit.model);
	Instance instance = GetInstance(in_hit.instance);

	if (in_hit.terrain)
	{
		model = TerrainModel();
		instance = TerrainInstance();
	}

	// How much of a voxel one pixel covers here. Derived from the hit distance rather than from
	// screen-space derivatives, which are meaningless across a silhouette where neighbouring
	// pixels are on different surfaces
	const float voxelsPerPixel = in_hit.t * shadingB.y / (model.voxelSize * instance.scale);

	// in_hit.gridNormal stays the geometric normal. Shadow rays are offset along it and the
	// ambient hemisphere is built from it, so it has to be the face the ray actually entered.
	// The shading normal only feeds the light response
	const float3 gridShadingNormal = shadingA.w > 0.5f && drawsFaded == false
		? ShadingNormal(model, in_hit.gridPoint, in_hit.gridNormal, voxelsPerPixel)
		: in_hit.gridNormal;

	const float3 geometricNormal = LocalToWorld(instance, in_hit.gridNormal);
	const float3 shadingNormal = LocalToWorld(instance, gridShadingNormal);

	// Wrapped rather than plain Lambert. A one voxel step turns the shading normal a long way
	// over a voxel and a half, and dot alone falls off a cliff there - which is what makes small
	// height changes in grass read as cuts. Standing in for light that scattered rather than
	// arriving straight, which is most of why real foliage has no hard terminator
	const float wrap = keyColour.w;
	float diffuse = saturate((dot(shadingNormal, keyDirection.xyz) + wrap) / (1.0f + wrap));

	// Inside the space the player is in the sun comes in from the ceiling down, or fading the roof would
	// only show a room in the dark. Softer than outdoors, so it still reads as indoors
	const float roomLight = 0.6f;
	const float seen = passesFaded ? CellSeen(SeeThroughCell(BlockOfPoint(in_worldPoint + geometricNormal * 0.02f))) : 0.0f;
	float reach = viewRange;

	if (seen > 0.0f)
	{
		reach = max(scene.seeThrough.y - in_worldPoint.y, 0.0f) / max(keyDirection.y, 0.0001f);
		diffuse *= seen * roomLight;
	}

	if (diffuse > 0.0f && drawsFaded == false && shadingB.z > 0.5f && IsInShadow(in_worldPoint, geometricNormal, reach))
	{
		diffuse = 0.0f;
	}

	Occlusion occlusion;
	occlusion.visibility = 1.0f;
	occlusion.occluderColour = float3(1.0f, 1.0f, 1.0f);

	if (shadingB.w > 0.5f && drawsFaded == false)
	{
		occlusion = VoxelAmbientOcclusion(model, in_hit.gridPoint, in_hit.gridNormal);
	}

	// Sky light arrives from above and ground bounce from below, so the two are the ends of a
	// hemisphere and the normal picks a point along it. This is what stops everything the key
	// misses from being one flat value - surfaces separate by which way they face even in shadow
	const float upness = saturate(shadingNormal.y * 0.5f + 0.5f);

	const float3 sky = skyColour.rgb * skyColour.w;
	const float3 ground = groundColour.rgb * groundColour.w;

	// What an occluded point still receives, per channel. Light in a crevice got there by
	// bouncing off the walls, so it is the occluder's own colour that arrives - a hollow in
	// grass fills with green light rather than fading towards black.
	//
	// The albedo is scaled because one bounce undercounts what really happens in a crevice, and
	// the floor is a minimum rather than the value itself, so a dark occluder can only ever
	// leave it where it already was. At a bounce of zero this collapses to the flat floor it
	// used to be, which is the A/B
	const float3 occludedReach = max(
		occlusion.occluderColour * ambientSettings.z,
		ambientSettings.x.xxx
	);

	// Occlusion is how much of the hemisphere a point can see, so it belongs on these two and
	// not on the key, which already has a real shadow ray of its own
	const float3 ambient = lerp(ground, sky, upness)
		* lerp(occludedReach, float3(1.0f, 1.0f, 1.0f), occlusion.visibility);

	const float3 key = keyColour.rgb * keyDirection.w * diffuse;

	const float3 lit = MaterialColour(model, in_hit.material) * (key + ambient);

	// Driven by the geometric normal so smoothing cannot remove it
	return lit * lerp(1.0f, AxisTint(geometricNormal), shadingA.z);
}

// Dark blue through green and yellow to red as the count rises to the scale, white past it
float3 HeatColour(float in_count, float in_scale)
{
	const float x = in_count / in_scale;

	if (x > 1.0f)
	{
		return float3(1.0f, 1.0f, 1.0f);
	}

	const float3 stops[5] = {
		float3(0.0f, 0.0f, 0.15f),
		float3(0.0f, 0.25f, 1.0f),
		float3(0.0f, 0.8f, 0.15f),
		float3(1.0f, 0.8f, 0.0f),
		float3(1.0f, 0.0f, 0.0f),
	};

	const float position = x * 4.0f;
	const int stop = min((int)position, 3);

	return lerp(stops[stop], stops[stop + 1], position - (float)stop);
}

// Where a camera ray enters the box of cells around the player, and what it enters it by. Whatever is in
// front of the box fades with that cell, so however much rock is over a deep cave it is passed in one step
struct BoxEntry
{
	float distance;
	float fade;
};

BoxEntry GetBoxEntry(float3 in_origin, float3 in_direction)
{
	const float blockMetres = (float)blockVoxels / voxelsPerMetre;
	const float3 boxMin = (float3)scene.seeThroughMin.xyz * blockMetres;
	const BoxHit box = IntersectBox(in_origin, in_direction, boxMin, boxMin + (float3)seeThroughSize * blockMetres);

	BoxEntry entry;
	entry.distance = box.hit ? max(box.tEnter, 0.0f) : 0.0f;
	entry.fade = box.hit ? CellFade(SeeThroughCell(BlockOfPoint(in_origin + in_direction * (entry.distance + 0.01f)))) : 0.0f;

	return entry;
}

// How much is shown of somewhere under a roof that the player cannot see into, once whatever hid it has
// faded. Enough to tell there is a room and not what is in it
static const float unseenLight = 0.12f;

float4 main(PSInput in_input) : SV_Target
{
	float2 ndc;
	ndc.x = in_input.uv.x * 2.0f - 1.0f;
	ndc.y = 1.0f - in_input.uv.y * 2.0f;

	const float scale = positionAndScale.w;
	const float aspect = rightAndAspect.w;

	const float3 origin = positionAndScale.xyz;
	const float3 direction = normalize(
		forward.xyz
		+ ndc.x * scale * aspect * rightAndAspect.xyz
		+ ndc.y * scale * up.xyz
	);

	// Nothing hit yet, so the sky stands and there is no distance to fog over
	float3 colour = SkyColour(direction);
	float distance = -1.0f;

	const float groundDistance = GroundDistance(origin, direction);

	// Whatever fades in front of the box is passed over without looking at it
	float terrainStart = 0.0f;

	if (passesFaded)
	{
		const BoxEntry entry = GetBoxEntry(origin, direction);
		terrainStart = entry.fade > 0.0f ? entry.distance : 0.0f;
	}

	// Passing the ground distance in as the limit lets an instance hidden behind the ground be
	// rejected by the box test rather than traversed and then thrown away
	const SceneHit hit = TraceScene(origin, direction, terrainStart, passesFaded, groundDistance > 0.0f ? groundDistance : viewRange, false);

	float opacity = 1.0f;

	if (drawsFaded)
	{
		const BoxEntry entry = GetBoxEntry(origin, direction);
		const float inside = CellFade(SeeThroughCell(BlockOfPoint(origin + direction * (hit.t + 0.01f))));
		const float fade = hit.hit && hit.terrain ? (hit.t < entry.distance ? entry.fade : inside) : 0.0f;

		if (fade <= 0.0f)
		{
			discard;
		}

		opacity = lerp(1.0f, scene.seeThrough.x, fade);
	}

	if (hit.hit)
	{
		const float3 hitPoint = origin + direction * hit.t;

		// Deep underground the camera itself is inside the rock, which is dark rather than a surface
		colour = SEE_THROUGH_PASS == 0 || hit.t > 0.01f ? ShadeVoxel(hit, hitPoint) : float3(0.0f, 0.0f, 0.0f);
		distance = hit.t;

		if (passesFaded)
		{
			const uint cell = SeeThroughCell(BlockOfPoint(hitPoint - direction * 0.02f));
			const float unseen = (cell >> seeThroughCoveredShift) != 0 ? 1.0f - CellSeen(cell) : 0.0f;

			colour *= lerp(1.0f, unseenLight, unseen * passedFade);
		}
	}
	else if (groundDistance > 0.0f)
	{
		colour = ShadeGround(origin + direction * groundDistance, groundDistance);
		distance = groundDistance;
	}

	if (distance > 0.0f)
	{
		colour = ApplyFog(colour, distance, direction);

		// Measured across the ground only, so it reads as the world thinning out with distance rather
		// than as a dome over the player
		const float2 fromCentre = (origin + direction * distance).xz - scene.terrainFade.xy;
		colour = lerp(colour, SkyColour(direction), smoothstep(scene.terrainFade.z, scene.terrainFade.w, length(fromCentre)));
	}

	// Drawn after the shading has run, so the counts include everything this pixel paid for
	if (shadingC.x > 0.5f)
	{
		const float count = shadingC.x < 1.5f ? (float)traversalSteps : (float)voxelReads;

		return float4(HeatColour(count, shadingC.y), 1.0f);
	}

	// Linear and unclamped. The present pass exposes, tonemaps and encodes it
	return float4(colour, opacity);
}
