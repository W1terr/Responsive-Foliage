#include "Perf.h"

namespace Perf
{
	namespace
	{
		constexpr double kWindow = 1.0;      // seconds averaged
		constexpr double kPeakWindow = 5.0;  // seconds the slowest frame is kept

		std::atomic<bool> on{ false };

		// main thread only
		std::array<std::int64_t, kParts> thisFrame{};  // ticks
		std::array<double, kParts>       sums{};       // ms in the current window
		double                           frameSum{ 0.0 };
		int                              frames{ 0 };
		std::int64_t                     windowStart{ 0 };
		std::int64_t                     lastFrame{ 0 };
		std::deque<std::pair<std::int64_t, float>> recent;  // (when, ms) of each frame, for the peak

		std::mutex lock;
		Stats      shown;

		std::int64_t Now()
		{
			LARGE_INTEGER t;
			QueryPerformanceCounter(&t);
			return t.QuadPart;
		}

		double Ms(std::int64_t a_ticks)
		{
			static const double perMs = [] {
				LARGE_INTEGER f;
				QueryPerformanceFrequency(&f);
				return static_cast<double>(f.QuadPart) / 1000.0;
			}();
			return static_cast<double>(a_ticks) / perMs;
		}

		void Reset()
		{
			thisFrame = {};
			sums = {};
			frameSum = 0.0;
			frames = 0;
			windowStart = 0;
			lastFrame = 0;
			recent.clear();
		}
	}

	void SetOn(bool a_on)
	{
		on = a_on;
	}

	bool On()
	{
		return on.load(std::memory_order_relaxed);
	}

	Timer::Timer(Part a_part) :
		part(a_part),
		start(On() ? Now() : 0)
	{}

	Timer::~Timer()
	{
		if (start != 0) {
			thisFrame[part] += Now() - start;
		}
	}

	void EndFrame()
	{
		if (!On()) {
			if (windowStart != 0) {
				Reset();
			}
			return;
		}
		const auto now = Now();
		if (windowStart == 0) {
			Reset();
			windowStart = now;
			lastFrame = now;
			return;
		}
		// a pause (a menu open, loading): that time isn't a frame, the window starts again
		if (Ms(now - lastFrame) > 250.0) {
			thisFrame = {};
			sums = {};
			frameSum = 0.0;
			frames = 0;
			windowStart = now;
			lastFrame = now;
			return;
		}
		// kPlants timed the whole plant update, the scan and the branches inside it included
		thisFrame[kPlants] = std::max<std::int64_t>(0, thisFrame[kPlants] - thisFrame[kScan] - thisFrame[kBranches]);
		double total = 0.0;
		for (std::size_t i = 0; i < kParts; ++i) {
			const double ms = Ms(thisFrame[i]);
			sums[i] += ms;
			total += ms;
		}
		thisFrame = {};
		frameSum += Ms(now - lastFrame);
		lastFrame = now;
		++frames;
		recent.emplace_back(now, static_cast<float>(total));
		while (!recent.empty() && Ms(now - recent.front().first) > kPeakWindow * 1000.0) {
			recent.pop_front();
		}
		if (Ms(now - windowStart) < kWindow * 1000.0) {
			return;
		}
		Stats s;
		for (std::size_t i = 0; i < kParts; ++i) {
			s.parts[i] = static_cast<float>(sums[i] / frames);
			s.average += s.parts[i];
		}
		s.frame = static_cast<float>(frameSum / frames);
		for (const auto& [when, ms] : recent) {
			s.peak = std::max(s.peak, ms);
		}
		{
			std::scoped_lock guard(lock);
			shown = s;
		}
		sums = {};
		frameSum = 0.0;
		frames = 0;
		windowStart = now;
	}

	Stats Get()
	{
		std::scoped_lock guard(lock);
		return shown;
	}
}
