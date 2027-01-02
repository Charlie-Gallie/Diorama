#include "client/BlockLooks.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "client/BlockEffects.hpp"
#include "solar/core/Log.hpp"
#include "solar/render/Renderer.hpp"
#include "world/BlockOptions.hpp"
#include "world/BlockTypes.hpp"

namespace solar
{
namespace
{
// Rust and moss are the same on everything. Paint is a material, and here only until one is chosen.
constexpr size_t EXTRA_SHADES = 8;
const std::vector<FileColor> RUST_COLORS = { { 70, 38, 26 }, { 112, 58, 32 }, { 150, 84, 44 }, { 176, 112, 66 } };
const std::vector<FileColor> MOSS_COLORS = { { 38, 54, 31 }, { 55, 73, 42 }, { 74, 93, 51 }, { 97, 115, 63 } };

// What is chosen about a block, with what it is made of.
struct Choices
{
	// The materials of the parts, which then get paint, rust and moss after them.
	std::vector<BlockPart> parts;
	int paint = 0;
	int rust = 0;
	int moss = 0;

	const DrawingSet* drawings = nullptr;

	Amount wear = Amount::NONE;
	Amount growth = Amount::NONE;
	bool isPainted = false;
};

Amount AmountOf(const world::BlockOption& in_option, std::string_view in_value)
{
	const auto place = std::find(in_option.values.begin(), in_option.values.end(), in_value);

	return static_cast<Amount>(std::min<std::ptrdiff_t>(place - in_option.values.begin(), 2));
}

bool IsOneOf(std::string_view in_family, std::initializer_list<std::string_view> in_families)
{
	return std::find(in_families.begin(), in_families.end(), in_family) != in_families.end();
}

// Sets one option. Returns false if this copy of the game has no such thing.
[[nodiscard]] bool Choose(
	const BlockFile& in_file,
	std::string_view in_package,
	const world::BlockChoice& in_choice,
	BlockReader& inout_reader,
	Choices& inout_choices
)
{
	const std::vector<world::BlockOption>& options = in_file.options.options;
	const auto option = std::find_if(options.begin(), options.end(), [&](const world::BlockOption& in_option)
	{
		return in_option.name == in_choice.option;
	});

	if (option == options.end())
	{
		return false;
	}

	if (in_choice.option == in_file.drawingOption)
	{
		const auto set = std::find_if(in_file.drawings.begin(), in_file.drawings.end(), [&](const DrawingSet& in_set)
		{
			return in_set.name == in_choice.value;
		});

		inout_choices.drawings = set != in_file.drawings.end() ? &*set : nullptr;
		return inout_choices.drawings != nullptr;
	}

	for (const PartOption& partOption : in_file.partOptions)
	{
		if (partOption.name != in_choice.option)
		{
			continue;
		}

		const auto listed = partOption.materials.find(in_choice.value);

		if (listed == partOption.materials.end() && partOption.materials.empty() == false)
		{
			return false;
		}

		for (size_t index = 0; index < partOption.parts.size(); ++index)
		{
			const std::string& name = partOption.materials.empty() ? in_choice.value : listed->second[index];
			const Material* const material = inout_reader.FindMaterial(name, in_package);

			if (material == nullptr)
			{
				return false;
			}

			inout_choices.parts[partOption.parts[index]].material = *material;
		}

		return true;
	}

	if (in_choice.option == PAINT_OPTION)
	{
		const Material* const material = inout_reader.FindMaterial(in_choice.value, in_package);

		if (material == nullptr)
		{
			return false;
		}

		inout_choices.parts[static_cast<size_t>(inout_choices.paint)].material = *material;
		inout_choices.isPainted = true;
		return true;
	}

	Amount& amount = in_choice.option == WEAR_OPTION ? inout_choices.wear : inout_choices.growth;
	amount = AmountOf(*option, in_choice.value);

	return true;
}

// Bare wood goes gray with age.
void FadeWood(Amount in_amount, std::vector<FileColor>& inout_colors)
{
	constexpr float FADED[] = { 0.0f, 0.2f, 0.5f };

	const float share = FADED[static_cast<size_t>(in_amount)];

	for (FileColor& color : inout_colors)
	{
		const float gray = static_cast<float>(color.red + color.green + color.blue) / 3.0f;

		const auto fade = [share, gray](uint8_t in_value)
		{
			const auto value = static_cast<float>(in_value);
			return static_cast<uint8_t>(std::lround(value + (gray - value) * share));
		};

		color = { .red = fade(color.red), .green = fade(color.green), .blue = fade(color.blue) };
	}
}

// Everything that age does to one of the block's own parts.
void AgePart(
	const BlockFile& in_file,
	const Choices& in_choices,
	int in_part,
	uint32_t in_seed,
	BlockSketch& inout_sketch
)
{
	const BlockPart& part = in_file.parts[static_cast<size_t>(in_part)];
	const std::string_view family = part.material.family;
	const bool isWood = family == "wood";
	const bool isHard = IsOneOf(family, { "wood", "stone", "plaster", "metal" });

	if (isWood || IsOneOf(family, { "stone", "plaster" }))
	{
		Crack(in_part, in_choices.wear, isWood, in_seed, inout_sketch);
	}

	if (isHard && in_choices.isPainted)
	{
		const PartEffect paint = { .part = in_part, .amount = in_choices.wear, .becomes = in_choices.paint };
		Paint(paint, isWood, in_seed, inout_sketch);
	}

	// What is painted wears as one with the paint.
	for (const int worn : { in_part, in_choices.paint })
	{
		if (worn == in_choices.paint && (isHard && in_choices.isPainted) == false)
		{
			continue;
		}

		if (part.under >= 0)
		{
			const PartEffect through = { .part = worn, .amount = in_choices.wear, .becomes = part.under };
			WearThrough(through, family == "ground", in_seed, inout_sketch);
		}

		if (family == "metal")
		{
			const PartEffect rust = { .part = worn, .amount = in_choices.wear, .becomes = in_choices.rust };
			Rust(rust, in_seed, inout_sketch);
		}
	}
}

// Draws one drawing with what is chosen, as shades of the parts of in_choices.
BlockSketch Sketch(
	const BlockFile& in_file,
	const Choices& in_choices,
	const BlockDrawing& in_drawing,
	uint32_t in_seed
)
{
	BlockSketch sketch;

	for (size_t voxel = 0; voxel < in_drawing.size(); ++voxel)
	{
		const BlockShade& shade = in_file.shades[in_drawing[voxel]];
		const size_t last = std::max<size_t>(in_file.parts[shade.part].shadeCount, 2) - 1;

		sketch.parts[voxel] = in_drawing[voxel] != 0 ? shade.part : BlockSketch::AIR;
		sketch.shades[voxel] = static_cast<float>(shade.step) / static_cast<float>(last);
	}

	for (size_t part = 0; part < in_file.parts.size(); ++part)
	{
		AgePart(in_file, in_choices, static_cast<int>(part), in_seed, sketch);
	}

	if (in_choices.growth != Amount::NONE)
	{
		for (size_t part = 0; part < in_choices.parts.size(); ++part)
		{
			const int number = static_cast<int>(part);
			const bool isOwn = part < in_file.parts.size();
			const bool canGrow = isOwn
				? IsOneOf(in_file.parts[part].material.family, { "wood", "stone", "plaster", "metal" })
				: number != in_choices.moss;

			if (canGrow)
			{
				GrowMoss({ .part = number, .amount = in_choices.growth, .becomes = in_choices.moss }, in_seed, sketch);
			}
		}
	}

	return sketch;
}
}

std::vector<BlockPattern> BlockLooks::Batch::GetPatterns() const
{
	std::vector<BlockPattern> patterns;

	for (size_t index = 0; index < grids.size(); ++index)
	{
		patterns.push_back({ .grid = &grids[index], .palette = &palettes[owners[index]] });
	}

	return patterns;
}

const BlockFile* BlockLooks::FindFile(const std::string& in_kind)
{
	if (const auto known = files.find(in_kind); known != files.end())
	{
		return &known->second;
	}

	BlockFile file;

	if (reader.Read(in_kind, file) != Error::NONE)
	{
		return nullptr;
	}

	return &files.emplace(in_kind, std::move(file)).first->second;
}

Error BlockLooks::Make(std::string_view in_name, Batch& inout_batch)
{
	std::string kind;
	std::vector<world::BlockChoice> chosen;

	if (world::SplitBlockName(in_name, kind, chosen) == false)
	{
		return Error::INVALID_DATA;
	}

	const BlockFile* const file = FindFile(kind);

	if (file == nullptr)
	{
		return Error::INVALID_DATA;
	}

	Choices choices;
	choices.parts = file->parts;
	choices.drawings = file->drawingOption.empty() ? &file->drawings.front() : nullptr;

	const auto addExtra = [&choices](const std::vector<FileColor>& in_colors)
	{
		choices.parts.push_back({ .material = { .colors = in_colors }, .shadeCount = EXTRA_SHADES });
		return static_cast<int>(choices.parts.size()) - 1;
	};

	choices.paint = addExtra(RUST_COLORS);
	choices.rust = addExtra(RUST_COLORS);
	choices.moss = addExtra(MOSS_COLORS);

	const std::string_view package = in_name.substr(0, in_name.find(':'));

	// The drawings are as the block has them unless they are among what is chosen.
	for (const world::BlockOption& option : file->options.options)
	{
		if (option.name == file->drawingOption)
		{
			chosen.insert(chosen.begin(), { .option = option.name, .value = option.values.front() });
		}
	}

	for (const world::BlockChoice& choice : chosen)
	{
		if (Choose(*file, package, choice, reader, choices) == false)
		{
			SOLAR_LOG_ERR(CORE, "{} cannot be shown, as {} has no {} here", in_name, choice.option, choice.value);
			return Error::INVALID_DATA;
		}
	}

	// The palette is every shade of every part, one after another from 1.
	voxel::Palette palette;
	std::vector<size_t> firstColors;
	size_t colorCount = 1;

	for (BlockPart& part : choices.parts)
	{
		if (part.material.family == "wood")
		{
			FadeWood(choices.wear, part.material.colors);
		}

		firstColors.push_back(colorCount);

		for (size_t shade = 0; shade < part.shadeCount && colorCount < voxel::paletteSize; ++shade, ++colorCount)
		{
			const FileColor color = BlendShade(part.material.colors, shade, part.shadeCount);

			palette.colours[colorCount] = Vec4(
				voxel::SrgbToLinear(color.red), voxel::SrgbToLinear(color.green), voxel::SrgbToLinear(color.blue), 1.0f
			);
		}
	}

	for (size_t index = 0; index < choices.drawings->drawings.size(); ++index)
	{
		// So that drawings of one block do not all wear in the same places.
		const uint32_t seed = static_cast<uint32_t>(index) * 97u;
		const BlockSketch sketch = Sketch(*file, choices, choices.drawings->drawings[index], seed);

		voxel::VoxelGrid& grid = inout_batch.grids.emplace_back();
		grid.size = IVec3(world::blockVoxels);
		grid.materials.reserve(sketch.parts.size());

		for (size_t voxel = 0; voxel < sketch.parts.size(); ++voxel)
		{
			if (sketch.parts[voxel] == BlockSketch::AIR)
			{
				grid.materials.push_back(0);
				continue;
			}

			const auto part = static_cast<size_t>(sketch.parts[voxel]);
			const auto last = static_cast<float>(choices.parts[part].shadeCount - 1);
			const auto step = static_cast<size_t>(std::lround(std::clamp(sketch.shades[voxel], 0.0f, 1.0f) * last));

			grid.materials.push_back(static_cast<uint8_t>(firstColors[part] + step));
		}

		inout_batch.owners.push_back(inout_batch.palettes.size());
	}

	const int drawingCount = static_cast<int>(choices.drawings->drawings.size());

	inout_batch.looks.push_back({
		.firstPattern = static_cast<int>(inout_batch.grids.size()) - drawingCount,
		.variantCount = drawingCount,
		.hasRandomTurn = file->hasRandomTurn,
	});
	inout_batch.palettes.push_back(palette);

	return Error::NONE;
}

Error BlockLooks::LoadAll(
	const world::BlockTypes& in_blockTypes,
	Renderer& inout_renderer,
	bool& out_wasTerrainForgotten
)
{
	out_wasTerrainForgotten = false;

	// Read into another one, so that a mistake leaves what there is alone.
	BlockLooks fresh;
	Batch batch;

	// Air has nothing to draw.
	batch.looks.push_back({});

	for (int type = world::airBlock.value + 1; type < in_blockTypes.GetCount(); ++type)
	{
		const std::string& name = in_blockTypes.Get({ static_cast<uint16_t>(type) }).name;

		if (const Error error = fresh.Make(name, batch); error != Error::NONE)
		{
			return error;
		}
	}

	*this = std::move(fresh);

	const std::vector<BlockPattern> patterns = batch.GetPatterns();

	return inout_renderer.SetBlockPatterns(patterns, batch.looks, out_wasTerrainForgotten);
}

Error BlockLooks::Add(const world::BlockTypes& in_blockTypes, int in_first, Renderer& inout_renderer)
{
	Batch batch;

	for (int type = in_first; type < in_blockTypes.GetCount(); ++type)
	{
		if (Make(in_blockTypes.Get({ static_cast<uint16_t>(type) }).name, batch) != Error::NONE)
		{
			batch.looks.push_back({});
		}
	}

	return inout_renderer.AddBlockPatterns(batch.GetPatterns(), batch.looks);
}
}
