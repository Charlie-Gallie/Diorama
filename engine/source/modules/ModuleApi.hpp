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
	// Anything the module imports that is not on that list is reported, and the module is refused.
	// So is a module that makes terrain if it imports anything it cannot call from a thread of its own
	[[nodiscard]] Error DefineImports(wasmtime::Linker& in_linker, const wasmtime::Module& in_module, std::string_view in_fileName, bool in_isGenerator);
}
