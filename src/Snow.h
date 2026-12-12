#pragma once

// Snow powder shaken off snowy branches: little tumbling flakes (meshes\ResponsiveFoliage\Snow.nif, the snow flakes
// of Responsive Grounds) that drift down on the wind, land and melt away. They hang from the node your character's 3D
// hangs from, positioned in world space.
namespace Snow
{
	void Init();   // loads the flakes (after the game's data is loaded)
	void Clear();  // every flake gone (loading a game)

	// a flake at a_at (world) moving with a_vel, coming down on a_ground at the latest
	void Spawn(const RE::NiPoint3& a_at, const RE::NiPoint3& a_vel, float a_ground);

	void Update(float a_dt);  // once per frame
}
