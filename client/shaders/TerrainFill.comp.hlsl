// Writes the same entry into every block of a box of the resident terrain, for land that has not arrived yet

#include "TerrainPass.hlsli"

[[vk::image_format("r32ui")]] [[vk::binding(0, 1)]] RWTexture3D<uint> terrainBlocks;

[numthreads(4, 4, 4)]
void main(uint3 in_id : SV_DispatchThreadID)
{
	if (all((int3)in_id < terrainPass.dispatchSize.xyz))
	{
		terrainBlocks[TerrainTexel(terrainPass.dispatchMin.xyz + (int3)in_id)] = (uint)terrainPass.fill.x;
	}
}
