#pragma once

#include "solar/core/Error.hpp"

#include <string_view>

namespace wasmtime
{
	class Linker;
	class Module;
}

namespace solar::modules
{
	// Defines every engine function a module imports, from the list in solar/modules/ModuleApi.inl.
	// Anything the module imports that is not on that list is reported, and the module is refused
	[[nodiscard]] Error DefineImports(wasmtime::Linker& in_linker, const wasmtime::Module& in_module, std::string_view in_fileName);
}
