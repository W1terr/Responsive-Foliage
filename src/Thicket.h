#pragma once

// Walking through tall bushes and tree branches (foliage around your hips and chest): you slow down a little, more
// with your weapon sheathed than with it out or in a fight, and with your weapon sheathed your arms part the leaves
// (Clip: a layer over your own walk; under branches and in bushes about as tall as you one arm shields your face, on
// the side they are, in hip-high bushes the hands push them aside low). Plants lower than your hips do nothing (Flora
// tells by how high the foliage around you reaches). Only the player.
namespace Thicket
{
	void Init();                    // after the data loaded: reads the animation
	// what Flora found around your body (a few times a second)
	struct Contact
	{
		bool  inside{ false };    // your body is in tall foliage now
		bool  shield{ false };    // tree branches, hanging vines or a bush about as tall as you: an arm shields the face
		float side{ 0.0f };       // where that plant is: units to your right (negative: left)
	};
	void Report(const Contact& a_contact);
	void Update(float a_dt);        // every frame after Flora, main thread
	void Pose();                    // right after the game animated the player's skeletons
	void Clear();                   // before a load, or the mod turned off

	// PlayerCharacter::Move: how much of this frame's walking is kept (1 = all)
	float SpeedFactor();
	void  Moved(float a_asked, float a_given);  // for the debug log: units the game asked to move, units let through
}
