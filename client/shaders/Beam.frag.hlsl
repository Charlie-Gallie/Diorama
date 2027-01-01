// How far every ray in a tile of the screen can go before it could meet anything, in metres. The scene pass starts its rays there,
// so the air they all cross is crossed once rather than by each of them

#include "SceneTrace.hlsli"

float main(PSInput in_input) : SV_Target
{
	const float2 middle = in_input.position.xy * beamTile * scene.pixel.xy;
	const float2 corner = 0.5f * beamTile * scene.pixel.xy;
	const float3 direction = CameraRay(middle);

	// No ray in the tile is ever further from the middle one than this, for each unit along it. The corners are half a pixel
	// past the last ray, more than a ray is ever moved within its pixel
	float growth = 0.0f;

	for (int index = 0; index < 4; ++index)
	{
		const float2 side = float2((index & 1) != 0 ? 1.0f : -1.0f, (index & 2) != 0 ? 1.0f : -1.0f);
		growth = max(growth, length(CameraRay(middle + corner * side) - direction));
	}

	const float blocksPerMetre = (float)voxelsPerMetre / blockVoxels;

	// A little short, so that rounding cannot start a ray inside something
	return max(FindClearDistance(positionAndScale.xyz * blocksPerMetre, direction * blocksPerMetre, 0.0f, growth * blocksPerMetre, viewRange) - 0.002f, 0.0f);
}
