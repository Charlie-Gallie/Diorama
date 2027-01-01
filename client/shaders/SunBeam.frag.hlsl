// The beams of the scene from the sun instead, which is the same for every point in a tile of it. A ray towards the sun only has to go
// as far as this, and not at all from anything further up. It only changes with the terrain, so it is kept from frame to frame

#include "SceneTrace.hlsli"

float main(PSInput in_input) : SV_Target
{
	const float3 key = keyDirection.xyz;
	const float blocksPerMetre = (float)voxelsPerMetre / blockVoxels;

	// Back from the tile to where its middle meets the plane square to the sun through the corner of the origin chunk
	const float2 along = (in_input.position.xy - float2(scene.sunBeamX.w, scene.sunBeamY.w)) * sunBeamTile * sunBeamTile;
	const float3 middle = scene.sunBeamX.xyz * along.x + scene.sunBeamY.xyz * along.y;

	// Too low for any of this to hold
	if (key.y < 0.05f)
	{
		return viewRange;
	}

	// From far enough up that there is nothing over it
	const float above = (scene.counts.z / blocksPerMetre + 1.0f - middle.y) / key.y;
	const float3 start = middle + key * above;

	// To the corners of the tile and a little over
	const float radius = (0.7072f * sunBeamTile + 0.002f) * blocksPerMetre;

	return above - FindClearDistance(start * blocksPerMetre, -key * blocksPerMetre, radius, 0.0f, viewRange) + 0.002f;
}
