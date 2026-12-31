#pragma once

#include "solar/render/ShadingSettings.hpp"

#include <vector>

namespace solar
{
	// Times the scene under a fixed list of shading setups from one camera, logs the results and
	// then asks to quit. A frame time read off the panel wanders by several milliseconds between
	// runs, which is as large as most optimisations, so this is the number to compare against
	class Benchmark
	{
	public:
		void Start();

		bool IsRunning() const { return running; }
		bool IsFinished() const { return finished; }

		// Called once a frame with the time the last frame took. Sets the shading the next frame
		// should be drawn with
		void Update(float in_deltaTime, ShadingSettings& inout_shading);

	private:
		struct Result
		{
			float mean = 0.0f;
			float median = 0.0f;
			float percentile95 = 0.0f;
			int frames = 0;
		};

		void FinishPhase();
		void Report() const;

		bool running = false;
		bool finished = false;
		int phase = 0;
		float phaseTime = 0.0f;
		std::vector<float> frameTimes;
		std::vector<Result> results;
	};
}
