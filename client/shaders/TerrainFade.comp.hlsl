// Writes into each block of the resident terrain how far it has faded away. What the block is stays there for when it comes
// back

#include "TerrainPass.hlsli"

// Four blocks to a number, going up a column first, then along x and then along z
[[vk::binding(0, 0)]] StructuredBuffer<uint> fades;
[[vk::image_format("r32ui")]] [[vk::binding(0, 1)]] RWTexture3D<uint> terrainBlocks;

[numthreads(4, 4, 4)]
void main(uint3 in_id : SV_DispatchThreadID)
{
	if (any((int3)in_id >= terrainPass.dispatchSize.xyz))
	{
		return;
	}

	const int3 block = terrainPass.dispatchMin.xyz + (int3)in_id;
	const uint3 texel = TerrainTexel(block);
	const uint entry = terrainBlocks[texel];

	const int3 place = block - terrainPass.fadeMin.xyz;
	uint fade = 0;

	// Anything beside or under what is given is whole, and whatever is over the highest of it goes with that
	if (all(place >= 0) && all(place.xz < terrainPass.fadeSize.xz))
	{
		const int y = min(place.y, terrainPass.fadeSize.y - 1);
		const uint four = fades[terrainPass.fadeMin.w + (place.z * terrainPass.fadeSize.x + place.x) * terrainPass.fadeSize.w + (y >> 2)];

		fade = (four >> (uint)((y & 3) * 8)) & (uint)gpuBlockFadeMask;
	}

	terrainBlocks[texel] = (entry & ~((uint)gpuBlockFadeMask << gpuBlockFadeShift)) | (fade << gpuBlockFadeShift);
}
