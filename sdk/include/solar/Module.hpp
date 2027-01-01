#pragma once

// What only a module needs: the functions the engine calls in it. Everything else comes from the
// engine's own headers, and the engine functions a module can call are listed in
// solar/modules/ModuleApi.inl. How much time and memory it may use is in solar/modules/ModuleLimits.hpp

#include <cstdint>

// How a function crosses the boundary depends on what the module is built for, so that is decided
// here and nowhere else. A WebAssembly module names its exports in the binary, and the attribute for
// that is the same in any compiler targeting WebAssembly on any platform. A native module, built only
// for debugging, is an ordinary shared library exporting the same names
#if defined(__wasm__)
	#define SOLAR_MODULE_EXPORT(name) __attribute__((export_name(#name)))
#elif defined(_WIN32)
	#define SOLAR_MODULE_EXPORT(name) __declspec(dllexport)
#else
	#define SOLAR_MODULE_EXPORT(name) __attribute__((visibility("default")))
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

	// In the module generating the world, once for each chunk the engine needs, in whole chunks from the
	// origin. It answers with world::SetChunk. Whatever it decides has to come from the seed and the
	// chunk alone, because the engine asks for chunks in any order and asks again after a rebuild.
	//
	// The engine runs several copies of the module, each on a thread of its own and with its own memory, while the game goes
	// on. So a module with this function only makes terrain: it has no OnTick, OnInit runs once in every copy, and it can only
	// call the functions marked for it in ModuleApi.inl. Anything else belongs in another module
	SOLAR_MODULE_EXPORT(OnGenerateChunk)
	void OnGenerateChunk(int64_t in_x, int64_t in_y, int64_t in_z);
}
