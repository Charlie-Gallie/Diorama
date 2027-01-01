#include "modules/ModuleApi.hpp"

#include "modules/ModuleBinding.hpp"
#include "solar/commands/Commands.hpp"
#include "solar/core/Log.hpp"
#include "solar/player/Player.hpp"
#include "solar/world/World.hpp"

#include <wasmtime.hh>

#include <string>
#include <string_view>

namespace solar::modules
{
	namespace
	{
		// clang-format off
		constexpr Binding moduleApi[] = {
#define SOLAR_API(function) MakeBinding<&function>(#function, false),
#define SOLAR_API_ANYWHERE(function) MakeBinding<&function>(#function, true),
#include "solar/modules/ModuleApi.inl"
#undef SOLAR_API_ANYWHERE
#undef SOLAR_API
		};
		// clang-format on

		// What WASI's own functions are imported from. The linker already has those
		constexpr std::string_view wasiModule = "wasi_snapshot_preview1";

		// A module calls the engine's plain declarations, so its linker leaves each one undefined and
		// it becomes an import from "env", named by the C++ mangled name. For a function in a namespace
		// that is _ZN, each part of the name as its length then its text, E, then the parameter types:
		//   _ZN5solar3log5WriteE...   is   solar::log::Write
		// Only the name is read. Wasmtime checks the Wasm types of the parameters when the module starts,
		// and the module build always compiles against the engine's current headers, so the C++ types agree
		bool ReadQualifiedName(std::string_view in_mangled, std::string& out_name)
		{
			out_name.clear();

			const bool isNested = in_mangled.starts_with("_ZN");

			if (!isNested && !in_mangled.starts_with("_Z"))
			{
				return false;
			}

			size_t position = isNested ? 3 : 2;

			while (true)
			{
				size_t length = 0;
				const size_t digitsStart = position;

				while (position < in_mangled.size() && in_mangled[position] >= '0' && in_mangled[position] <= '9' && length < 4096)
				{
					length = length * 10 + static_cast<size_t>(in_mangled[position] - '0');
					++position;
				}

				if (position == digitsStart || length == 0 || length > in_mangled.size() - position)
				{
					return false;
				}

				if (!out_name.empty())
				{
					out_name += "::";
				}

				out_name += in_mangled.substr(position, length);
				position += length;

				// A plain _Z name has one part. A nested one runs until E
				if (!isNested)
				{
					return true;
				}

				if (position < in_mangled.size() && in_mangled[position] == 'E')
				{
					return true;
				}
			}
		}

		const Binding* FindBinding(std::string_view in_name)
		{
			for (const Binding& binding : moduleApi)
			{
				if (binding.name == in_name)
				{
					return &binding;
				}
			}

			return nullptr;
		}
	}

	Error DefineImports(wasmtime::Linker& in_linker, const wasmtime::Module& in_module, std::string_view in_fileName, bool in_isGenerator)
	{
		// Every problem is reported rather than only the first, so one build shows all that is missing
		bool isComplete = true;
		std::string name;

		for (const wasmtime::ImportType::Ref& import : in_module.imports())
		{
			if (import.module() == wasiModule)
			{
				continue;
			}

			if (import.module() != "env" || !ReadQualifiedName(import.name(), name))
			{
				SOLAR_LOG_ERR(MODULES, "{} imports {}.{}, which is neither defined in the module nor part of the module API", in_fileName, import.module(), import.name());
				isComplete = false;
				continue;
			}

			const Binding* binding = FindBinding(name);

			if (binding == nullptr)
			{
				// Engine functions are all in solar::, so anything else is the module's own and was
				// declared without being defined
				if (name.starts_with("solar::"))
				{
					SOLAR_LOG_ERR(MODULES, "{} calls {}, which is not part of the module API. Add SOLAR_API({}) to engine/include/solar/modules/ModuleApi.inl", in_fileName, name, name);
				}
				else
				{
					SOLAR_LOG_ERR(MODULES, "{} calls {}, which is not defined anywhere in the module", in_fileName, name);
				}

				isComplete = false;
				continue;
			}

			if (in_isGenerator && binding->isForGenerators == false)
			{
				SOLAR_LOG_ERR(MODULES, "{} calls {}, which a module that makes terrain cannot, as it runs beside the game rather than in it. Do that in another module", in_fileName, name);
				isComplete = false;
				continue;
			}

			auto defined = binding->define(in_linker, import.module(), import.name(), binding->name);

			if (!defined)
			{
				SOLAR_LOG_ERR(MODULES, "Could not give {} {}: {}", in_fileName, name, defined.err().message());
				isComplete = false;
			}
		}

		return isComplete ? Error::NONE : Error::INVALID_DATA;
	}
}
