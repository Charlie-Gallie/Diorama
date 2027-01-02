#include "world/BlockOptions.hpp"

#include <algorithm>
#include <cstddef>

#include "core/PlainName.hpp"
#include "solar/text/Format.hpp"

namespace solar::world
{
namespace
{
constexpr char PACKAGE_SEPARATOR = ':';

bool Contains(const std::vector<std::string>& in_values, std::string_view in_value)
{
	return std::find(in_values.begin(), in_values.end(), in_value) != in_values.end();
}

// A material may have its package in front of it, and anything else is a plain name.
bool IsValue(std::string_view in_text)
{
	const size_t middle = in_text.find(PACKAGE_SEPARATOR);

	if (middle == std::string_view::npos)
	{
		return IsPlainName(in_text);
	}

	return IsPlainName(in_text.substr(0, middle)) && IsPlainName(in_text.substr(middle + 1));
}

// A material of the block's own package goes without the package, so that it has one name only.
std::string_view Shorten(std::string_view in_value, std::string_view in_package)
{
	const size_t middle = in_value.find(PACKAGE_SEPARATOR);

	return in_value.substr(0, middle) == in_package && middle != std::string_view::npos
		? in_value.substr(middle + 1)
		: in_value;
}

bool HasValue(
	const BlockOption& in_option,
	std::string_view in_value,
	std::string_view in_package,
	const MaterialFamilies& in_families
)
{
	if (Contains(in_option.values, in_value))
	{
		return true;
	}

	if (in_option.family.empty())
	{
		return false;
	}

	const bool hasPackage = in_value.find(PACKAGE_SEPARATOR) != std::string_view::npos;
	const std::string material = hasPackage
		? std::string(in_value)
		: std::string(in_package) + PACKAGE_SEPARATOR + std::string(in_value);
	const auto found = in_families.find(material);

	return found != in_families.end() && found->second == in_option.family;
}

// Whether an option is set to one of some values. in_chosen has every option of the kind.
bool IsOneOf(const std::vector<BlockChoice>& in_chosen, const BlockLimit::Values& in_values)
{
	return std::any_of(in_chosen.begin(), in_chosen.end(), [&in_values](const BlockChoice& in_choice)
	{
		return in_choice.option == in_values.option && Contains(in_values.values, in_choice.value);
	});
}

// The first thing that a limit does not allow, or null if it allows all of it.
const BlockLimit::Values* FindForbidden(const std::vector<BlockChoice>& in_chosen, const BlockLimit& in_limit)
{
	const auto isChosen = [&in_chosen](const BlockLimit::Values& in_values)
	{
		return IsOneOf(in_chosen, in_values);
	};

	if (std::all_of(in_limit.when.begin(), in_limit.when.end(), isChosen) == false)
	{
		return nullptr;
	}

	for (const BlockLimit::Values& values : in_limit.what)
	{
		if (IsOneOf(in_chosen, values) != in_limit.isOnly)
		{
			return &values;
		}
	}

	return nullptr;
}
}

bool SplitBlockName(std::string_view in_name, std::string& out_kind, std::vector<BlockChoice>& out_choices)
{
	const size_t open = in_name.find('[');

	out_kind = in_name.substr(0, open);
	out_choices.clear();

	if (open == std::string_view::npos)
	{
		return true;
	}

	if (in_name.ends_with(']') == false)
	{
		return false;
	}

	std::string_view rest = in_name.substr(open + 1, in_name.size() - open - 2);

	while (rest.empty() == false)
	{
		const size_t end = std::min(rest.find(','), rest.size());
		const std::string_view choice = rest.substr(0, end);
		const size_t middle = choice.find('=');

		if (middle == std::string_view::npos)
		{
			return false;
		}

		const std::string_view option = choice.substr(0, middle);
		const std::string_view value = choice.substr(middle + 1);

		if (IsPlainName(option) == false || IsValue(value) == false)
		{
			return false;
		}

		out_choices.push_back({ .option = std::string(option), .value = std::string(value) });
		rest.remove_prefix(std::min(end + 1, rest.size()));
	}

	return true;
}

bool ResolveVariation(
	std::string_view in_kind,
	const BlockOptions& in_options,
	const MaterialFamilies& in_families,
	const std::vector<BlockChoice>& in_choices,
	std::string& out_name,
	std::string& out_reason
)
{
	const std::string_view package = in_kind.substr(0, in_kind.find(PACKAGE_SEPARATOR));

	std::vector<BlockChoice> chosen;

	for (const BlockOption& option : in_options.options)
	{
		chosen.push_back({ .option = option.name, .value = option.values.front() });
	}

	for (size_t index = 0; index < in_choices.size(); ++index)
	{
		const BlockChoice& choice = in_choices[index];
		const auto isSame = [&choice](const auto& in_other)
		{
			return in_other.option == choice.option;
		};

		const auto place = std::find_if(chosen.begin(), chosen.end(), isSame);
		const auto before = in_choices.begin() + static_cast<std::ptrdiff_t>(index);

		if (place == chosen.end())
		{
			out_reason = text::Format("{} has no option called {}", in_kind, choice.option);
			return false;
		}

		if (std::any_of(in_choices.begin(), before, isSame))
		{
			out_reason = text::Format("{} is given twice", choice.option);
			return false;
		}

		const std::string_view value = Shorten(choice.value, package);
		const BlockOption& option = in_options.options[static_cast<size_t>(place - chosen.begin())];

		if (HasValue(option, value, package, in_families) == false)
		{
			out_reason = text::Format("{} of {} cannot be {}", choice.option, in_kind, choice.value);
			return false;
		}

		place->value = value;
	}

	for (const BlockLimit& limit : in_options.limits)
	{
		if (const BlockLimit::Values* const forbidden = FindForbidden(chosen, limit); forbidden != nullptr)
		{
			out_reason = text::Format("{} does not allow that {} with the rest", in_kind, forbidden->option);
			return false;
		}
	}

	out_name = in_kind;
	char before = '[';

	for (size_t index = 0; index < chosen.size(); ++index)
	{
		if (chosen[index].value == in_options.options[index].values.front())
		{
			continue;
		}

		out_name += before;
		out_name.append(chosen[index].option).append("=").append(chosen[index].value);
		before = ',';
	}

	if (before == ',')
	{
		out_name += ']';
	}

	return true;
}
}
