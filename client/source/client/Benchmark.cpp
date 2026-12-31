#include "client/Benchmark.hpp"

#include "solar/core/Log.hpp"

#include <algorithm>
#include <iterator>
#include <numeric>

namespace solar
{
	namespace
	{
		// Long enough for the GPU's clocks to settle after a change. The first setup also waits out
		// startup, whose frames were found still uneven a second in
		constexpr float settleSeconds = 1.0f;
		constexpr float warmUpSeconds = 3.0f;
		constexpr float measureSeconds = 4.0f;

		struct Phase
		{
			const char* name;
			bool smoothNormals;
			bool ambientOcclusion;
			bool shadows;
		};

		// Everything on first, so each setup after it reads as what turning one thing off saves.
		// Camera rays only is what they cost on their own, and everything on again at the end shows
		// how far the machine drifted during the run
		constexpr Phase phases[] = {
			{ "All on", true, true, true },
			{ "No smooth normals", false, true, true },
			{ "No ambient occlusion", true, false, true },
			{ "No shadows", true, true, false },
			{ "Camera rays only", false, false, false },
			{ "All on again", true, true, true },
		};

		constexpr int phaseCount = static_cast<int>(std::size(phases));
	}

	void Benchmark::Start()
	{
		running = true;
		finished = false;
		phase = 0;
		phaseTime = -warmUpSeconds;
		frameTimes.clear();
		results.clear();

		SOLAR_LOG_INFO(RENDER, "Benchmark started, {} setups of {:.0f} s each after {:.0f} s to warm up", phaseCount, settleSeconds + measureSeconds, warmUpSeconds);
	}

	void Benchmark::Update(float in_deltaTime, ShadingSettings& inout_shading)
	{
		if (running == false)
		{
			return;
		}

		phaseTime += in_deltaTime;

		if (phaseTime > settleSeconds)
		{
			frameTimes.push_back(in_deltaTime);
		}

		if (phaseTime >= settleSeconds + measureSeconds)
		{
			FinishPhase();

			++phase;
			phaseTime = 0.0f;
			frameTimes.clear();

			if (phase == phaseCount)
			{
				running = false;
				finished = true;
				Report();
				return;
			}
		}

		// Starting from the defaults each time, so the result does not depend on what the panel was
		// left at
		const Phase& current = phases[phase];

		inout_shading = ShadingSettings{};
		inout_shading.smoothNormals = current.smoothNormals;
		inout_shading.ambientOcclusion = current.ambientOcclusion;
		inout_shading.shadows = current.shadows;
	}

	void Benchmark::FinishPhase()
	{
		Result result;
		result.frames = static_cast<int>(frameTimes.size());

		if (frameTimes.empty() == false)
		{
			std::sort(frameTimes.begin(), frameTimes.end());

			const size_t count = frameTimes.size();
			const float total = std::accumulate(frameTimes.begin(), frameTimes.end(), 0.0f);

			result.mean = total / static_cast<float>(count) * 1000.0f;
			result.median = frameTimes[count / 2] * 1000.0f;
			result.percentile95 = frameTimes[std::min(count - 1, count * 95 / 100)] * 1000.0f;
		}

		results.push_back(result);
	}

	void Benchmark::Report() const
	{
		for (int index = 0; index < phaseCount; ++index)
		{
			const Result& result = results[index];

			SOLAR_LOG_INFO(
				RENDER,
				"{}: {:.1f} ms mean, {:.1f} median, {:.1f} at the 95th percentile, over {} frames",
				phases[index].name,
				result.mean,
				result.median,
				result.percentile95,
				result.frames
			);
		}

		// Medians, because one stall drags a mean by a couple of milliseconds. The two runs with
		// everything on are averaged, so a slow drift during the run is split evenly rather than
		// landing on whichever feature happened to be measured last
		const float allOn = (results[0].median + results[5].median) * 0.5f;

		SOLAR_LOG_INFO(
			RENDER,
			"Smooth normals cost {:.1f} ms, ambient occlusion {:.1f}, shadows {:.1f}, and the camera rays alone take {:.1f}. Drift between the first and last run {:.1f} ms",
			allOn - results[1].median,
			allOn - results[2].median,
			allOn - results[3].median,
			results[4].median,
			results[5].median - results[0].median
		);
	}
}
