#pragma once

#include "SceneShared.hlsli"
#include "solar/render/CutawayView.hpp"

namespace solar
{
	static_assert(CutawayMap::layerCount == shader::cutawayLayers, "The view and the shader have to agree on the layers");
	static_assert(CutawayMap::width == shader::cutawaySize && CutawayMap::height == shader::roomLightHeight, "The view and the shader have to agree on the size of a map");
	static_assert(BlockFades::gone == shader::blockGone && BlockFades::clear == shader::blockClear, "The view and the shader have to agree on when a block has gone");

	// A map as the shader is given it, with positions counted from in_originBlock and its layers in the texture from
	// in_firstLayer on
	inline shader::CutawayConstants MakeCutawayConstants(const CutawayMap& in_map, const glm::i64vec3& in_originBlock, int in_firstLayer)
	{
		shader::CutawayConstants constants;
		constants.corner = shader::int4(IVec3(in_map.minBlock - in_originBlock), in_map.layers & ((1 << shader::cutawayCutLayers) - 1));

		for (int layer = 0; layer < shader::cutawayCutLayers; ++layer)
		{
			constants.lows[layer] = shader::int4(in_map.lows[static_cast<size_t>(layer)], in_map.edge);
			constants.highs[layer] = shader::int4(in_map.highs[static_cast<size_t>(layer)], in_firstLayer + layer);
		}

		return constants;
	}

	// Where the light of a map is, with in_volume being which of the two that is in
	inline shader::int4 MakeLitRoom(const CutawayMap& in_map, const glm::i64vec3& in_originBlock, int in_volume)
	{
		return shader::int4(IVec3(in_map.minBlock - in_originBlock), in_map.lights.empty() ? -1 : in_volume);
	}
}
