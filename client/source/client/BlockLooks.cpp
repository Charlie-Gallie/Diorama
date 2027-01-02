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

// How far along something is, in the order the options have it.
enum class Amount
{
	NONE,
	SOME,
	MUCH,
	ALL,
};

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

	return static_cast<Amount>(std::min<std::ptrdiff_t>(place - in_option.values.begin(), 3));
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
	constexpr float FADED[] = { 0.0f, 0.2f, 0.5f, 0.6f };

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

// How much of a block has aged when it is worn, old and bare, and has some and thick moss. Nothing has more moss.
constexpr float WORN_SHARES[] = { 0.0f, 0.3f, 0.6f, 1.0f };
constexpr float MOSS_SHARES[] = { 0.0f, 0.3f, 0.65f, 0.65f };

float GetAged(const Choices& in_choices)
{
	return std::max(
		WORN_SHARES[static_cast<size_t>(in_choices.wear)], MOSS_SHARES[static_cast<size_t>(in_choices.growth)]
	);
}

// Where both have a share, the smaller one keeps to the middle of what has aged.
float GetCut(const Choices& in_choices, float in_share)
{
	return (GetAged(in_choices) - in_share) * 0.9f;
}

// What has to be the same for two blocks to age as one. Ground does whatever grows on it. Anything else is made of
// something, and a new board next to an old one stays new.
std::string GetAgingSort(
	const BlockFile& in_file,
	std::string_view in_kind,
	const std::vector<world::BlockChoice>& in_chosen
)
{
	std::string sort(in_kind);

	const bool isGround = std::any_of(in_file.parts.begin(), in_file.parts.end(), [](const BlockPart& in_part)
	{
		return in_part.under >= 0 && in_part.material.family == "ground";
	});

	if (isGround)
	{
		return sort;
	}

	for (const world::BlockChoice& choice : in_chosen)
	{
		if (choice.option != WEAR_OPTION && choice.option != MOSS_OPTION)
		{
			sort += "," + choice.option + "=" + choice.value;
		}
	}

	return sort;
}

// One of the block's drawings before it ages.
struct Drawn
{
	BlockSketch sketch;

	// Of each of the block's own parts.
	std::vector<int> grains;
};

Drawn Draw(const BlockFile& in_file, const BlockDrawing& in_drawing)
{
	Drawn drawn;

	for (size_t voxel = 0; voxel < in_drawing.size(); ++voxel)
	{
		const BlockShade& shade = in_file.shades[in_drawing[voxel]];
		const size_t last = std::max<size_t>(in_file.parts[shade.part].shadeCount, 2) - 1;

		drawn.sketch.parts[voxel] = in_drawing[voxel] != 0 ? shade.part : BlockSketch::AIR;
		drawn.sketch.shades[voxel] = static_cast<float>(shade.step) / static_cast<float>(last);
	}

	for (size_t part = 0; part < in_file.parts.size(); ++part)
	{
		const bool isWood = in_file.parts[part].material.family == "wood";
		drawn.grains.push_back(isWood ? FindGrain(drawn.sketch, static_cast<int>(part)) : NO_GRAIN);
	}

	return drawn;
}

// Everything that age does to one of the block's own parts.
void AgePart(
	const BlockFile& in_file,
	const Choices& in_choices,
	int in_part,
	int in_grain,
	const BlockAge& in_age,
	BlockSketch& inout_sketch
)
{
	const BlockPart& part = in_file.parts[static_cast<size_t>(in_part)];
	const std::string_view family = part.material.family;
	const bool isPainted = in_choices.isPainted && IsOneOf(family, { "wood", "stone", "plaster", "metal" });
	const float cut = GetCut(in_choices, WORN_SHARES[static_cast<size_t>(in_choices.wear)]);

	if (in_choices.wear == Amount::NONE)
	{
		if (isPainted)
		{
			Paint(in_part, in_choices.paint, inout_sketch);
		}

		return;
	}

	if (IsOneOf(family, { "wood", "stone", "plaster" }))
	{
		Weather(in_part, in_grain, in_age, inout_sketch);
	}

	if (isPainted)
	{
		// Painted whole, and then given back what was there where it has come off.
		BlockSketch painted = inout_sketch;
		Paint(in_part, in_choices.paint, painted);
		WearThrough(
			{ .part = in_choices.paint, .becomes = in_part, .cut = cut, .grain = in_grain }, in_age, painted
		);

		for (size_t voxel = 0; voxel < painted.parts.size(); ++voxel)
		{
			if (painted.parts[voxel] == in_choices.paint)
			{
				inout_sketch.parts[voxel] = in_choices.paint;
				inout_sketch.shades[voxel] = painted.shades[voxel];
			}
		}
	}

	if (family == "metal")
	{
		Rust({ .part = in_part, .becomes = in_choices.rust, .cut = cut }, in_age, inout_sketch);
	}

	if (part.under >= 0 && family == "ground")
	{
		TreadAway({ .part = in_part, .becomes = part.under, .cut = cut }, in_age, inout_sketch);
	}
	else if (part.under >= 0)
	{
		// Deeper in than where the paint has gone.
		WearThrough({ .part = in_part, .becomes = part.under, .cut = cut + 0.15f }, in_age, inout_sketch);
	}
}

// A drawing with everything that is chosen done to it, as shades of the parts of in_choices.
BlockSketch Age(const BlockFile& in_file, const Choices& in_choices, const Drawn& in_drawn, const BlockAge& in_age)
{
	BlockSketch sketch = in_drawn.sketch;

	for (size_t part = 0; part < in_file.parts.size(); ++part)
	{
		AgePart(in_file, in_choices, static_cast<int>(part), in_drawn.grains[part], in_age, sketch);
	}

	if (in_choices.growth == Amount::NONE)
	{
		return sketch;
	}

	const float cut = GetCut(in_choices, MOSS_SHARES[static_cast<size_t>(in_choices.growth)]);

	for (size_t part = 0; part < in_choices.parts.size(); ++part)
	{
		const int number = static_cast<int>(part);
		const bool isOwn = part < in_file.parts.size();
		const bool canGrow = isOwn
			? IsOneOf(in_file.parts[part].material.family, { "wood", "stone", "plaster", "metal" })
			: number != in_choices.moss;

		if (canGrow)
		{
			GrowMoss({ .part = number, .becomes = in_choices.moss, .cut = cut }, in_age, sketch);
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

void BlockLooks::Batch::FillGroup()
{
	while (grids.size() % BlockPattern::groupSize != 0)
	{
		voxel::VoxelGrid last = grids.back();
		grids.push_back(std::move(last));
		owners.push_back(palettes.size());
	}
}

void BlockLooks::MakeMissing(Batch& inout_batch)
{
	constexpr uint8_t BLACK = 1;
	constexpr uint8_t MAGENTA = 2;
	constexpr int SQUARE = world::blockVoxels / 2;

	voxel::Palette palette;
	palette.colours[BLACK] = Vec4(0.0f, 0.0f, 0.0f, 1.0f);
	palette.colours[MAGENTA] = Vec4(0.8f, 0.0f, 0.8f, 1.0f);

	inout_batch.looks.push_back({ .firstPattern = static_cast<int>(inout_batch.grids.size()), .variantCount = 1 });
	inout_batch.owners.push_back(inout_batch.palettes.size());

	voxel::VoxelGrid& grid = inout_batch.grids.emplace_back();
	grid.size = IVec3(world::blockVoxels);

	for (int z = 0; z < world::blockVoxels; ++z)
	{
		for (int y = 0; y < world::blockVoxels; ++y)
		{
			for (int x = 0; x < world::blockVoxels; ++x)
			{
				const bool isBlack = (x / SQUARE + y / SQUARE + z / SQUARE) % 2 == 0;
				grid.materials.push_back(isBlack ? BLACK : MAGENTA);
			}
		}
	}

	inout_batch.FillGroup();
	inout_batch.palettes.push_back(palette);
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

	std::vector<Drawn> drawings;

	for (const BlockDrawing& drawing : choices.drawings->drawings)
	{
		drawings.push_back(Draw(*file, drawing));
	}

	const float aged = GetAged(choices);
	const int patternCount = aged > 0.0f ? agedPatternCount : static_cast<int>(drawings.size());

	const auto add = [&](size_t in_drawing, const BlockAge& in_age)
	{
		const BlockSketch sketch = Age(*file, choices, drawings[in_drawing % drawings.size()], in_age);

		voxel::VoxelGrid& grid = inout_batch.grids.emplace_back();
		grid.size = IVec3(world::blockVoxels);
		grid.materials.resize(sketch.parts.size());

		for (size_t voxel = 0; voxel < sketch.parts.size(); ++voxel)
		{
			if (sketch.parts[voxel] != BlockSketch::AIR)
			{
				const auto part = static_cast<size_t>(sketch.parts[voxel]);
				const auto last = static_cast<float>(choices.parts[part].shadeCount - 1);
				const auto step = static_cast<size_t>(std::lround(std::clamp(sketch.shades[voxel], 0.0f, 1.0f) * last));

				grid.materials[voxel] = static_cast<uint8_t>(firstColors[part] + step);
			}
		}

		inout_batch.owners.push_back(inout_batch.palettes.size());
	};

	const int firstPattern = static_cast<int>(inout_batch.grids.size());

	if (aged > 0.0f)
	{
		constexpr int ALL_CORNERS = 255;

		// In the order of AgedPattern.
		for (int seed = 0; seed < 2 * agedEndPatterns; ++seed)
		{
			add(static_cast<size_t>(seed), { .corners = seed < agedEndPatterns ? 0 : ALL_CORNERS, .seed = seed });
		}

		for (int corners = 1; corners < ALL_CORNERS; ++corners)
		{
			// Spread out, so that blocks with nearly the same corners differ.
			const int seed = corners * 37 / 8 + corners;
			add(static_cast<size_t>(seed), { .corners = corners, .seed = seed });
		}
	}
	else
	{
		for (size_t index = 0; index < drawings.size(); ++index)
		{
			add(index, {});
		}
	}

	inout_batch.FillGroup();

	inout_batch.looks.push_back({
		.firstPattern = firstPattern,
		.variantCount = patternCount,
		// Turned any way, what has aged would not meet what has in the next block.
		.hasRandomTurn = file->hasRandomTurn && aged == 0.0f,
		.aged = aged,
		.agingSort = agingSorts.emplace(GetAgingSort(*file, kind, chosen), static_cast<int>(agingSorts.size()) + 1)
						 .first->second,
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
		const world::BlockDefinition& block = in_blockTypes.Get({ static_cast<uint16_t>(type) });

		if (block.isMissing)
		{
			MakeMissing(batch);
			continue;
		}

		if (const Error error = fresh.Make(block.name, batch); error != Error::NONE)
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
		const world::BlockDefinition& block = in_blockTypes.Get({ static_cast<uint16_t>(type) });

		if (block.isMissing)
		{
			MakeMissing(batch);
		}
		else if (Make(block.name, batch) != Error::NONE)
		{
			batch.looks.push_back({});
		}
	}

	return inout_renderer.AddBlockPatterns(batch.GetPatterns(), batch.looks);
}
}
