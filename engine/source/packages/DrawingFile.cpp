#include "packages/DrawingFile.hpp"

#include <algorithm>
#include <cstddef>
#include <string_view>

#include "solar/core/Log.hpp"

namespace solar
{
namespace
{
constexpr char AIR_LETTER = '.';

// These would end or escape the text that the letters are written in.
constexpr std::string_view RESERVED_LETTERS = ".'\"\\";

// Reads one line of a drawing, which is a row of every layer.
[[nodiscard]] bool ReadRow(
	const std::string& in_path,
	uint32_t in_line,
	std::string_view in_row,
	const DrawingLetters& in_letters,
	int in_z,
	BlockDrawing& inout_drawing
)
{
	constexpr size_t SIZE = world::blockVoxels;

	// The letters of each layer, and the space after it.
	constexpr size_t STRIDE = SIZE + 1;
	constexpr size_t LENGTH = SIZE * STRIDE - 1;

	if (in_row.size() != LENGTH)
	{
		SOLAR_LOG_ERR(
			CORE, "{}:{}: a line of a drawing should be {} groups of {} letters, {} characters in all, and this has {}",
			in_path, in_line, SIZE, SIZE, LENGTH, in_row.size()
		);
		return false;
	}

	for (size_t place = 0; place < LENGTH; ++place)
	{
		const char letter = in_row[place];
		const size_t x = place % STRIDE;
		const size_t y = place / STRIDE;

		if (x == SIZE)
		{
			if (letter != ' ')
			{
				SOLAR_LOG_ERR(CORE, "{}:{}: character {} should be a space", in_path, in_line, place + 1);
				return false;
			}

			continue;
		}

		const uint8_t number = in_letters[static_cast<uint8_t>(letter)];

		if (number == 0 && letter != AIR_LETTER)
		{
			SOLAR_LOG_ERR(CORE, "{}:{}: no part has the letter at character {}", in_path, in_line, place + 1);
			return false;
		}

		inout_drawing[(static_cast<size_t>(in_z) * SIZE + y) * SIZE + x] = number;
	}

	return true;
}
}

bool IsDrawingLetter(char in_letter)
{
	return in_letter > ' ' && in_letter <= '~' && RESERVED_LETTERS.find(in_letter) == std::string_view::npos;
}

bool ReadDrawing(
	const std::string& in_path,
	const toml::node& in_node,
	const DrawingLetters& in_letters,
	BlockDrawing& out_drawing
)
{
	const std::string text = in_node.value_exact<std::string>().value_or("");
	const toml::source_region& source = in_node.source();

	// The line break after the opening quotes is not part of the text, so the lines are counted from the end.
	const auto breaks = static_cast<uint32_t>(std::count(text.begin(), text.end(), '\n'));
	uint32_t line = source.end.line - std::min(breaks, source.end.line);

	std::string_view rest = text;
	int row = 0;

	while (rest.empty() == false)
	{
		const size_t end = std::min(rest.find('\n'), rest.size());
		std::string_view content = rest.substr(0, end);

		if (content.ends_with('\r'))
		{
			content.remove_suffix(1);
		}

		if (row < world::blockVoxels && ReadRow(in_path, line, content, in_letters, row, out_drawing) == false)
		{
			return false;
		}

		rest.remove_prefix(std::min(end + 1, rest.size()));
		++row;
		++line;
	}

	if (row != world::blockVoxels)
	{
		SOLAR_LOG_ERR(
			CORE, "{}:{}: a drawing should be text of {} lines, and this has {}",
			in_path, source.begin.line, world::blockVoxels, row
		);
		return false;
	}

	return true;
}
}
