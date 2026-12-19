#pragma once

// What only a module needs. Engine headers are included directly, and this holds the entry points the
// engine calls and, until the binding generator writes them, the calls into the engine

#include "solar/text/Format.hpp"

#include <cstdint>
#include <string>
#include <type_traits>

// How a function crosses the boundary depends on what the module is built for, so that is decided
// here and nowhere else. A WebAssembly module names its exports and imports in the binary, and the
// attributes for that are the same in any compiler targeting WebAssembly on any platform
#if defined(__wasm__)
	#define SOLAR_MODULE_EXPORT(name) __attribute__((export_name(#name)))
	#define SOLAR_ENGINE_IMPORT(name) __attribute__((import_module("solar"), import_name(#name)))
#else
	#error "Modules are only built for WebAssembly so far. A native build for debugging would add its own definitions here"
#endif

// Functions the engine calls. A module defines whichever it needs as an ordinary global function, such
// as void OnTick() { ... }, and leaves the rest out. The declarations here are what let the engine find
// a definition, so nothing has to be marked in the module itself
extern "C"
{
	// Once, after the module has started
	SOLAR_MODULE_EXPORT(OnInit)
	void OnInit();

	// Every simulation tick, 60 times a second
	SOLAR_MODULE_EXPORT(OnTick)
	void OnTick();
}

// Functions the engine provides. A module can only pass numbers across, so text goes as where it
// starts in the module's memory and how long it is, and the engine reads it from there
extern "C"
{
	SOLAR_ENGINE_IMPORT(log)
	void solar_log(const char* in_text, uint32_t in_length);
}

namespace solar::log
{
	// Formats with the engine's own formatter, so a literal brace is written {{ or }}
	template <typename... Args>
	void Info(text::FormatString<std::type_identity_t<Args>...> in_format, const Args&... in_args)
	{
		const std::string message = text::Format(in_format, in_args...);

		solar_log(message.data(), static_cast<uint32_t>(message.size()));
	}
}
