#pragma once

// What the compute passes over the resident terrain share: which blocks they cover, and where those are kept

#include "SceneShared.hlsli"

cbuffer TerrainPass : register(b0, space2)
{
	TerrainPassConstants terrainPass;
};

static const int3 residentSize = int3(terrainSlotsX, terrainSlotsY, terrainSlotsZ) * chunkBlocks;

bool IsResident(int3 in_block)
{
	return all(in_block >= 0) && all(in_block < residentSize);
}

// Where a block is kept in the block texture. The texture wraps, so this is the world block masked
uint3 TerrainTexel(int3 in_block)
{
	return uint3((terrainPass.residentMin.xyz + in_block) & (residentSize - 1));
}
