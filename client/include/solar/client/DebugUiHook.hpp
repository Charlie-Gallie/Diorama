#pragma once

#include "solar/core/DVec3.hpp"

#include <cstdint>

namespace solar::net
{
	struct FakeConditions;
}

namespace solar
{
	class Console;
	struct AtmosphereSettings;
	struct Camera;
	struct CameraPreset;
	struct ConsoleSettings;
	struct FollowCameraSettings;
	struct LightSettings;
	struct PostSettings;
	struct ShadingSettings;

	// What the debug UI is allowed to see and change.
	// The convention is that pointers are writable - devtools writes through them and the engine reads the
	// result on the next frame - and values are read-only readouts filled in by whoever knows them.
	// Requests are writable flags the engine clears once it has acted on them.
	// Forward declarations only, so this header stays free of any subsystem it describes.
	struct DebugUiContext
	{
		// F1 hides the panel and leaves the frame time overlay
		bool* isPanelVisible = nullptr;

		// Puts everything the panel saves back to how it was written in the code
		bool* resetSettings = nullptr;

		// Drawn whether or not the panel is
		Console* console = nullptr;
		ConsoleSettings* consoleSettings = nullptr;

		// --- Camera ---

		Camera* camera = nullptr;

		// Following the player, or the free fly camera. Choosing a preset switches to flying
		bool* followPlayer = nullptr;
		FollowCameraSettings* follow = nullptr;

		const CameraPreset* cameraPresets = nullptr;
		int cameraPresetCount = 0;

		// --- Rendering ---

		ShadingSettings* shading = nullptr;
		LightSettings* lights = nullptr;
		AtmosphereSettings* atmosphere = nullptr;
		PostSettings* post = nullptr;

		// Times a fixed list of shading setups from the first preset and logs the results
		bool* startBenchmark = nullptr;
		bool isBenchmarking = false;

		int sceneWidth = 0;
		int sceneHeight = 0;
		int instanceCount = 0;

		// --- Test props ---

		// The test model with the character and a Menger sponge beside it, for judging the look
		bool* showTestProps = nullptr;

		// An index into modelNames, applied by the engine on change
		int* modelIndex = nullptr;

		const char* const* modelNames = nullptr;
		int modelCount = 0;

		// --- Player ---

		bool hasPlayer = false;
		DVec3 playerPosition;
		DVec3 playerVelocity;
		bool playerOnGround = false;

		// The block under the cursor, in whole blocks, and its type
		bool cursorOnBlock = false;
		int64_t cursorBlock[3] = { 0, 0, 0 };
		const char* cursorBlockName = "";
		double cursorDistance = 0.0;

		// How many times the world has been clicked with each button, and the type of block the last one was on, or empty
		int leftClicks = 0;
		int rightClicks = 0;
		const char* clickedBlockName = "";

		// --- World ---

		uint64_t seed = 0;
		int chunkCount = 0;
		int entityCount = 0;

		// The box of chunks kept around the player, how many in it are still to generate and how long it
		// last took to fill
		int terrainMin[3] = { 0, 0, 0 };
		int terrainSize[3] = { 0, 0, 0 };
		int pendingChunks = 0;
		float lastFillMilliseconds = 0.0f;

		// Regenerates every chunk in view from the generator
		bool* regenerateTerrain = nullptr;

		struct Module
		{
			const char* name = "";
			bool isRunning = false;
			uint64_t buildCount = 0;
			double tickMilliseconds = 0.0;

			// In bytes, and 0 for a native module
			uint64_t memory = 0;
		};

		const Module* modules = nullptr;
		int moduleCount = 0;

		// --- Network ---

		// How bad to pretend the connection is
		net::FakeConditions* fakeConditions = nullptr;

		// From asking the server something to its answer
		float roundTripMilliseconds = 0.0f;

		// How far behind the newest news of them entities are drawn, to keep them moving evenly
		float smoothingMilliseconds = 0.0f;

		struct Message
		{
			const char* name = "";
			bool isSent = false;
			float perSecond = 0.0f;
			float bytesPerSecond = 0.0f;
			uint64_t total = 0;
		};

		const Message* messages = nullptr;
		int messageCount = 0;
	};

	using DebugUiCallback = void (*)(DebugUiContext& inout_context);
}
