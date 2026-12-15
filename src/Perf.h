#pragma once

// What the mod costs per frame (Troubleshooting > Performance monitor): the time its work takes on the main thread,
// in parts, averaged over the last second, and the slowest frame of the last few seconds.
namespace Perf
{
	enum Part : std::size_t
	{
		kScan,      // finding plants and who pushes them (4 times a second)
		kPlants,    // leaning plants, springs, sounds and snow decisions (timed around the whole update, the parts inside
		            // it taken out)
		kBranches,  // parting branches: copying meshes, bending their vertices, new vertex buffers
		kEffects,   // snow flakes and sounds playing
		kParts
	};

	void SetOn(bool a_on);
	bool On();

	// times a part of this frame's work (nothing while the monitor is off)
	class Timer
	{
	public:
		explicit Timer(Part a_part);
		~Timer();
		Timer(const Timer&) = delete;
		Timer& operator=(const Timer&) = delete;

	private:
		Part          part;
		std::int64_t  start{ 0 };
	};

	// once per frame after the mod's work
	void EndFrame();

	struct Stats
	{
		float                         average{ 0.0f };  // ms per frame, last second
		float                         peak{ 0.0f };     // ms, slowest frame of the last 5 seconds
		float                         frame{ 0.0f };    // ms per frame of the whole game, last second
		std::array<float, kParts>     parts{};          // ms per frame each, last second
	};
	Stats Get();  // any thread
}
