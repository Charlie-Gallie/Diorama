#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "solar/core/Error.hpp"
#include "solar/core/Math.hpp"

namespace solar
{
class Renderer;

// Every model that entities can have, each from a file of its own. "base:tire" is assets/entities/tire.vox.
class ModelFiles
{
public:
	struct Model
	{
		// With the package it is in.
		std::string name;

		Vec3 extentMeters = { 0.0f, 0.0f, 0.0f };

		// Whether the cursor can select it, rather than whatever is behind it.
		bool isSelectable = true;
	};

	// Reads all of them and hands them to the renderer.
	// If anything is wrong with one, what there was is left as it is.
	[[nodiscard]] Error Load(Renderer& inout_renderer);

	// Loads them again if a file was saved, once it has stopped changing.
	void ReloadChanged(Renderer& inout_renderer);

	// The number the renderer has for it, or -1 if there is no such model.
	int Find(std::string_view in_name) const;

	const Model& Get(int in_model) const
	{
		return models[static_cast<size_t>(in_model)];
	}

private:
	// In the order the renderer has them.
	std::vector<Model> models;

	int64_t loadedTime = 0;
	int64_t lastSeenTime = 0;
};
}
