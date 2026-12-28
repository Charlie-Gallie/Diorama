#pragma once

#include "solar/core/Math.hpp"

#include <cstdint>

namespace solar
{
	// A box of blocks around the player, one byte each, saying what the camera sees through and what it may
	// see beyond. The bytes are laid out as SceneShared.hlsli describes, with x fastest, then y, then z
	struct SeeThroughView
	{
		// Null when nothing is seen through
		const uint8_t* cells = nullptr;

		// The lowest block of the box, in world blocks
		glm::i64vec3 minBlock = { 0, 0, 0 };

		// Every cell that has faded at all is from fadedMin up to but not including fadedMax, counted from
		// minBlock
		IVec3 fadedMin = { 0, 0, 0 };
		IVec3 fadedMax = { 0, 0, 0 };

		// Goes up whenever the cells change, so they are only uploaded then
		uint64_t revision = 0;

		// How much of a surface is left once it has fully faded
		float opacity = 0.15f;

		// How high the room the player is in reaches, in metres. Sunlight comes in from there
		float ceiling = 0.0f;
	};
}
