#include "SceneTrace.hlsli"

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

// A shading normal that follows the shape a group of voxels describes rather than the face the ray happened to enter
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
static const int aoSamples = 3;
static const float aoSpacing = 4.0f; // the last sample would be at the full radius, where it counts for nothing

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
			const float distance = aoRadius * pow((s + 1.0f) / aoSpacing, 2.0f);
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

	const float maximum = aoDirections * aoSpacing * 0.5f;

	Occlusion result;
	result.visibility = saturate(1.0f - occlusion / maximum);

	// White where nothing was in the way, so an unoccluded point is left exactly as it was
	result.occluderColour = blockedWeight > 0.0f
		? blocked / blockedWeight
		: float3(1.0f, 1.0f, 1.0f);

	return result;
}

// Whether every sample above would find air: the point is on a block's outermost face, and the air block in
// front of that face has more air on all four sides
bool IsOpenGround(float3 in_point, float3 in_normal)
{
	const int3 front = BlockOfVoxel((int3)floor(in_point + in_normal * 0.5f));
	const int3 behind = BlockOfVoxel((int3)floor(in_point - in_normal * 0.5f));

	if (all(front == behind))
	{
		return false;
	}

	const uint entry = TerrainBlock(front);
	const uint facing = in_normal.x != 0.0f ? 1u : (in_normal.y != 0.0f ? 2u : 4u);
	const uint sides = 7u & ~facing;

	return GetBlockPattern(entry).solid == false && ((entry >> gpuBlockOpenShift) & sides) == sides;
}

// Offset off the surface so the ray does not immediately strike the voxel it is leaving. Measured
// in metres rather than in voxels, because the instances a shadow ray crosses may each be a
// different density
static const float shadowBias = 0.002f;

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
	return TraceScene(start, keyDirection.xyz, WholeRay(), 0.0f, GetSunBeam(start, viewRange), (uint)instanceInCurrent, max(min(ambientSettings.y, in_reach) - skip, 0.0f), float2(0.0f, 0.0f), true).hit;
}

// Biased towards the horizon, where nearly all of a visible sky gradient sits
float3 SkyColour(float3 in_direction)
{
	return lerp(skyHorizon.rgb, skyZenith.rgb, pow(saturate(in_direction.y), 0.45f));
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
	return lerp(SkyColour(in_direction), in_colour, exp(-max(in_distance - groundDark.w, 0.0f) * skyHorizon.w));
}

struct Surface
{
	float3 colour;
	float3 normal;
	float tint;
};

// A block's surface as it looks from here. One ray a pixel lands on a line one voxel wide or misses it, and
// which of the two makes patterns that crawl, so as a voxel nears the size of a pixel this settles on the
// average of what is around it, and on the way a slope faces rather than each of its steps
Surface GetTerrainSurface(SceneHit in_hit, float3 in_gridPoint, float3 in_normal, float3 in_direction, float in_voxelsPerPixel)
{
	Surface surface;
	surface.colour = blockColours[in_hit.material].rgb;
	surface.normal = in_normal;
	surface.tint = AxisTint(in_hit.gridNormal);

	// More voxels fit into a pixel along a surface seen at a glance
	const float along = in_voxelsPerPixel / max(abs(dot(in_hit.gridNormal, in_direction)), 0.2f);
	const float colourBlend = smoothstep(0.7f, 1.6f, along);
	const float slopeBlend = smoothstep(0.35f, 0.75f, in_voxelsPerPixel);

	if (colourBlend > 0.0f)
	{
		surface.colour = lerp(surface.colour, blockColours[in_hit.material + patternColours].rgb, colourBlend);
	}

	if (slopeBlend > 0.0f)
	{
		const float4 facing = blockColours[in_hit.material + 2 * patternColours];

		if (facing.w > 0.5f)
		{
			// Undoes the block's quarter turn, the other way about from PatternVoxel
			const uint turns = GetTurns(TerrainBlock(BlockOfVoxel((int3)floor(in_gridPoint - in_hit.gridNormal * 0.5f))));
			float3 slope = facing.xyz;

			if (turns == 1)
			{
				slope = float3(-slope.z, slope.y, slope.x);
			}
			else if (turns == 2)
			{
				slope = float3(-slope.x, slope.y, -slope.z);
			}
			else if (turns == 3)
			{
				slope = float3(slope.z, slope.y, -slope.x);
			}

			// Not for the sides of the slope, which are flat
			if (dot(slope, in_hit.gridNormal) > 0.3f)
			{
				surface.normal = normalize(lerp(surface.normal, slope, slopeBlend));
				surface.tint = lerp(surface.tint, AxisTint(slope * abs(slope)), slopeBlend);
			}
		}
	}

	return surface;
}

// How a surface is lit. All of it in the open, and less in and around the room the player is in
struct Lighting
{
	// How much of the sun there is, and how far away something can be and still cast a shadow here
	float sun;
	float reach;

	// Whether what is around it counts. Not where something was cut through, as what it was cut from is still there
	bool hasOcclusion;
};

float3 ShadeVoxel(SceneHit in_hit, float3 in_worldPoint, float3 in_direction, Lighting in_lighting)
{
	// HLSL's conditional operator cannot choose between structs, hence the branch
	Instance instance = GetInstance(in_hit.instance);
	Model model = GetModel(instance.model);

	if (in_hit.terrain)
	{
		model = TerrainModel();
		instance = TerrainInstance();
	}

	// Worked out again rather than kept from the trace, as anything kept takes registers all the way through it
	const float3 gridPoint = in_hit.terrain
		? in_worldPoint * voxelsPerMetre
		: WorldToLocal(instance, in_worldPoint - instance.position) / (model.voxelSize * instance.scale) + float3(model.size.x * 0.5f, 0.0f, model.size.z * 0.5f);

	// How much of a voxel one pixel covers here. Derived from the hit distance rather than from
	// screen-space derivatives, which are meaningless across a silhouette where neighbouring
	// pixels are on different surfaces
	const float voxelsPerPixel = in_hit.t * shadingB.y / (model.voxelSize * instance.scale);

	// in_hit.gridNormal stays the geometric normal. Shadow rays are offset along it and the
	// ambient hemisphere is built from it, so it has to be the face the ray actually entered.
	// The shading normal only feeds the light response
	const float3 gridShadingNormal = isDetailed && shadingA.w > 0.5f
		? ShadingNormal(model, gridPoint, in_hit.gridNormal, voxelsPerPixel)
		: in_hit.gridNormal;

	const float3 geometricNormal = LocalToWorld(instance, in_hit.gridNormal);

	Surface surface;

	if (in_hit.terrain)
	{
		surface = GetTerrainSurface(in_hit, gridPoint, gridShadingNormal, in_direction, voxelsPerPixel);
	}
	else
	{
		surface.colour = paletteColours[in_hit.material].rgb;
		surface.normal = LocalToWorld(instance, gridShadingNormal);
		surface.tint = AxisTint(geometricNormal);
	}

	const float3 shadingNormal = surface.normal;

	// Wrapped rather than plain Lambert. A one voxel step turns the shading normal a long way
	// over a voxel and a half, and dot alone falls off a cliff there - which is what makes small
	// height changes in grass read as cuts. Standing in for light that scattered rather than
	// arriving straight, which is most of why real foliage has no hard terminator
	const float wrap = keyColour.w;
	float diffuse = saturate((dot(shadingNormal, keyDirection.xyz) + wrap) / (1.0f + wrap));

	diffuse *= in_lighting.sun;

	if (diffuse > 0.0f && shadingB.z > 0.5f)
	{
		// A face turned away from the sun is in its own shadow
		if (dot(geometricNormal, keyDirection.xyz) <= 0.0f || IsInShadow(in_worldPoint, geometricNormal, in_lighting.reach))
		{
			diffuse = 0.0f;
		}
	}

	Occlusion occlusion;
	occlusion.visibility = 1.0f;
	occlusion.occluderColour = float3(1.0f, 1.0f, 1.0f);

	if (isDetailed && shadingB.w > 0.5f && in_lighting.hasOcclusion && (in_hit.terrain && IsOpenGround(gridPoint, in_hit.gridNormal)) == false)
	{
		occlusion = VoxelAmbientOcclusion(model, gridPoint, in_hit.gridNormal);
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

	const float3 lit = surface.colour * (key + ambient);

	// Driven by the geometric normal so smoothing cannot remove it
	return lit * lerp(1.0f, surface.tint, shadingA.z);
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

// Metres out from a surface to look for the block of air in front of it. Grooves are cut up to two voxels into a
// block, and closer than this would find the block itself
static const float outOfGrooves = 0.08f;

// What there is where nothing can be seen: the rock around a cave, and a room the player is not in
static const float3 surroundings = float3(0.026f, 0.027f, 0.032f);

// The line round the room the player is in, and how wide it is, in blocks
static const float3 roomOutline = float3(0.55f, 0.75f, 0.95f);
static const float roomOutlineWidth = 0.2f;

// The player where something hides them. A shade over what is in the way, with a line round it
static const float3 hiddenPlayerFill = float3(0.06f, 0.09f, 0.13f);
static const float3 hiddenPlayerOutline = float3(0.25f, 0.38f, 0.52f);
static const float hiddenPlayerStrength = 0.7f;

// How light a point is and by what, going by the block of air it is in. What moves with the player is as light as the room
// they are in. The brightness is negative on the line round that, which spares it a value of its own all the way through the
// shading
Lighting GetRoomLighting(int in_shown, float3 in_point, bool in_isFloor, bool in_isInRoom, out float out_brightness)
{
	const int4 room = scene.litRooms[in_shown];
	const float3 settings = scene.roomLights[in_shown].xyz;

	Lighting lighting;
	lighting.sun = 1.0f;
	lighting.reach = viewRange;
	lighting.hasOcclusion = true;
	out_brightness = 1.0f;

	if (room.w < 0)
	{
		return lighting;
	}

	const float3 block = in_point * ((float)voxelsPerMetre / blockVoxels);
	const int3 place = (int3)floor(block) - room.xyz;
	const bool isInMap = all(place >= 0) && all(place < int3(cutawaySize, roomLightHeight, cutawaySize));

	out_brightness = settings.z;

	if (isInMap)
	{
		const uint light = roomLight.Load(int4(place.y, place.x, place.z + room.w * cutawaySize, 0));
		const uint kind = in_isInRoom ? (uint)roomLightRoom : light >> roomLightKindShift;

		out_brightness = in_isInRoom ? 1.0f : (float)(light & (uint)roomLightMask) / (float)roomLightMask;
		lighting.sun = kind == (uint)roomLightRoom ? settings.x : (kind == (uint)roomLightCovered ? 0.0f : 1.0f);

		const uint column = kind == (uint)roomLightRoom ? cutawayColumns.Load(int4(place.xz, room.w * cutawayLayers + cutawayLightLayer, 0)) : 0u;
		const int low = (int)(column & (uint)cutawayHeightMask);
		const int high = (int)((column >> cutawayHighShift) & (uint)cutawayHeightMask);

		// Never from over the ceiling, which is where the light would be let in if it was not drawn
		const float toCeiling = max((room.y + high) * ((float)blockVoxels / voxelsPerMetre) - in_point.y, 0.0f) / max(keyDirection.y, 0.0001f);

		lighting.reach = kind == (uint)roomLightRoom ? min(settings.y, low < high ? toCeiling : settings.y) : viewRange;

		const uint borders = column >> cutawayBorderShift;
		const float2 along = frac(block.xz);
		const bool4 isNear = bool4(along.x < roomOutlineWidth, along.x > 1.0f - roomOutlineWidth, along.y < roomOutlineWidth, along.y > 1.0f - roomOutlineWidth);

		if (in_isFloor && scene.cutaway.y > 0.0f && low < high && place.y == low && any(and(isNear, (borders & uint4(1, 2, 4, 8)) != 0)))
		{
			out_brightness = -1.0f;
		}
	}

	return lighting;
}

// Whether the pixels on all four sides of one show the player too, whatever is in front of them
bool IsPlayerAround(float2 in_uv)
{
	const int player = (int)scene.counts.w;
	const float2 pixel = float2(ddx(in_uv.x), ddy(in_uv.y));

	for (int side = 0; side < 4; ++side)
	{
		const float2 beside = side < 2 ? float2(side == 0 ? 1.0f : -1.0f, 0.0f) : float2(0.0f, side == 2 ? 1.0f : -1.0f);

		if (TraceInstance(player, positionAndScale.xyz, CameraRay(in_uv + pixel * beside), cutawayNever).hit == false)
		{
			return false;
		}
	}

	return true;
}

float4 main(PSInput in_input) : SV_Target
{
	const float3 origin = positionAndScale.xyz;
	const float3 direction = CameraRay(in_input.uv);

	const float order = GetPixelOrder(in_input.position.xy);
	const int shown = order < scene.cutaway.x ? 0 : 1;

	pixelState = (uint)(order * blockGone) << pixelFadeShift;

	const CutawayConstants cutaway = scene.cutaways[shown];
	CutawayRay cut = WholeRay();

	if (cutaway.corner.w != 0)
	{
		const float blocksPerMetre = (float)voxelsPerMetre / blockVoxels;
		cut = CutRay(cutawayColumns, cutaway, origin * blocksPerMetre - (float3)cutaway.corner.xyz, direction * blocksPerMetre);
	}

	// Passing the ground distance in as the limit lets an instance hidden behind the ground be
	// rejected by the box test rather than traversed and then thrown away
	const float groundDistance = GroundDistance(origin, direction);
	const float worldEnd = groundDistance > 0.0f ? groundDistance : viewRange;
	const SceneHit hit = TraceScene(origin, direction, cut, beams.Load(int3((int2)in_input.position.xy / beamTile, 0)), viewRange, shown == 0 ? (uint)instanceInCurrent : (uint)instanceInLast, worldEnd, in_input.uv, false);

	// All that is needed of the cut and the trace is worked out here. A value that only one side of a branch uses still
	// takes a register while the other side runs
	const bool isNowhere = hit.hit == false && cut.start >= cutawayNever; // the ray never comes to anywhere that is drawn

	// The end of a cut is only ever reached in the middle of something by cutting through it
	const bool isCut = hit.terrain && min(abs(hit.t - cut.start), abs(hit.t - cut.gapEnd)) < 2.0f * cutBias;

	// Anything in front of them has a distance, and a cut away part of the world is in front of everything
	const bool isPlayerHidden = hit.playerT < cutawayNever && hit.playerT > hit.t;

	// Negative where there is only the sky, which has nothing to fog over
	const float distance = hit.hit ? hit.t : (isNowhere ? -1.0f : groundDistance);

	float3 colour = isNowhere ? surroundings : SkyColour(direction);

	if (hit.hit)
	{
		const float3 hitPoint = origin + direction * distance;
		const bool isInRoom = hit.terrain == false && (GetInstance(hit.instance).flags & (uint)instanceInRoom) != 0;

		float brightness = 1.0f;
		Lighting lighting = GetRoomLighting(shown, hitPoint + (hit.terrain ? hit.gridNormal * outOfGrooves : float3(0.0f, 0.0f, 0.0f)), hit.terrain && hit.gridNormal.y > 0.5f, isInRoom, brightness);

		if (isCut)
		{
			lighting.sun = 0.0f;
			lighting.hasOcclusion = false;
			brightness = 1.0f;
		}

		colour = float3(0.0f, 0.0f, 0.0f);

		if (brightness != 0.0f)
		{
			colour = ShadeVoxel(hit, hitPoint, direction, lighting) * abs(brightness);
		}

		// The last of the light gives way to the dark rather than to black
		colour += surroundings * saturate(1.0f - abs(brightness) / roomLightOutside);

		if (brightness < 0.0f)
		{
			colour = lerp(colour, roomOutline, scene.cutaway.y);
		}
	}
	else if (distance > 0.0f)
	{
		colour = ShadeGround(origin + direction * distance, distance);
	}

	if (distance > 0.0f)
	{
		colour = ApplyFog(colour, distance, direction);

		// Measured across the ground only, so it reads as the world thinning out with distance rather
		// than as a dome over the player
		const float3 reachedPoint = origin + direction * distance;
		const float2 fromCentre = reachedPoint.xz - scene.terrainFade.xy;
		const float outwards = smoothstep(scene.terrainFade.z, scene.terrainFade.w, length(fromCentre));

		// And down from there, or the ground would end at a line for someone high above it.
		const float downwards =
			smoothstep(scene.terrainDepthFade.y, scene.terrainDepthFade.z, scene.terrainDepthFade.x - reachedPoint.y);

		colour = lerp(colour, SkyColour(direction), max(outwards, downwards));
	}

	if (isPlayerHidden)
	{
		colour = lerp(colour, IsPlayerAround(in_input.uv) ? hiddenPlayerFill : hiddenPlayerOutline, hiddenPlayerStrength);
	}

	// Drawn after the shading has run, so the counts include everything this pixel paid for
	if (isDetailed && shadingC.x > 0.5f)
	{
		return float4(HeatColour((float)GetCount(), shadingC.y), 1.0f);
	}

	// Linear and unclamped. The present pass exposes, tonemaps and encodes it. The distance is left for blending with
	// the frames before, moved up for an instance as it may be moving
	const float reached = distance > 0.0f ? min(distance, instanceDistance - 1.0f) : instanceDistance - 1.0f;

	return float4(colour, reached + ((hit.hit && hit.terrain == false) || isPlayerHidden ? instanceDistance : 0.0f));
}
