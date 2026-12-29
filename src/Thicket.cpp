#include "Thicket.h"

#include "Clip.h"
#include "Settings.h"

namespace Thicket
{
	namespace
	{
		constexpr float kHoldInside = 0.4f;   // seconds you still count as in the bushes after the last sign of it (gaps)
		constexpr float kFadeIn = 0.5f;       // seconds the animation takes to come on
		constexpr float kFadeOut = 0.7f;      // and to go off
		constexpr float kSlowIn = 0.3f;       // seconds the slowdown takes to set in
		constexpr float kSlowOut = 0.45f;     // and to wear off
		constexpr float kWalkSpeed = 75.0f;   // units/s the clip walks at its own pace (used until your steps are read)
		constexpr float kMinSpeed = 20.0f;    // slower than this counts as standing: the arms go down
		constexpr float kFullSpeed = 60.0f;   // from this the arms are fully up
		constexpr float kSwap = 0.5f;         // seconds one animation takes to turn into another (branches / bushes, arm)
		constexpr float kSideMargin = 10.0f;  // branches this far (units) to one side of your middle pick the arm

		Settings::Values tuning;
		std::uint32_t    tuningRevision{ 0 };

		float sinceInside{ 1e3f };  // seconds since Flora last found you in tall foliage
		float weight{ 0.0f };       // the animation on the body, 0..1
		float poseTime{ 0.0f };     // seconds of game time Pose hasn't played yet
		bool  tracking{ false };    // your steps are read (walking, the animation on in the menu)
		float slow{ 0.0f };         // share of your speed taken away now
		bool  posed{ false };       // the layer is on the skeleton (to take it off once)
		bool  leftArm{ true };      // the left hand is free (no torch)

		// which animation: branches and tall bushes (one arm shields the face) or hip-high ones (the hands push low)
		float     sinceShield{ 1e3f };    // seconds since Flora last found foliage at your face
		bool      wantShield{ false };    // the arm one (chosen while you are in foliage, kept as the arms go down)
		bool      rightSide{ false };     // that plant was on your right last: the right arm goes up
		Clip::Mix mix;                    // what is on now (moves over to what is wanted in kSwap)

		RE::NiPoint3 lastPos;
		bool         havePos{ false };
		float        speed{ 0.0f };  // smoothed, units/s on the ground plane

		std::atomic<float> factor{ 1.0f };  // what Move keeps (main thread writes, Move reads)

		// debug log: what the slowdown did
		float logTimer{ 0.0f };
		float movedAsked{ 0.0f };  // units the game asked to move (Move)
		float movedGiven{ 0.0f };  // units we let it

		void ReadTuning()
		{
			if (const auto revision = Settings::Revision(); revision != tuningRevision) {
				tuning = Settings::Copy();
				tuningRevision = revision;
			}
		}

		float Follow(float a_value, float a_target, float a_time, float a_dt)
		{
			return a_value + (a_target - a_value) * (1.0f - std::exp(-a_dt / std::max(a_time * 0.4f, 1e-3f)));
		}

		float Smooth(float a_t)
		{
			const float t = std::clamp(a_t, 0.0f, 1.0f);
			return t * t * (3.0f - 2.0f * t);
		}

		bool OnGround(RE::PlayerCharacter* a_player)
		{
			const auto* controller = a_player->GetCharController();
			return controller && controller->context.currentState == RE::hkpCharacterStateType::kOnGround;
		}

		// you can walk through bushes at all: on your feet, on the ground, not riding, swimming, sitting or down
		bool Walking(RE::PlayerCharacter* a_player)
		{
			const auto* state = a_player->AsActorState();
			return state && !a_player->IsOnMount() && !state->IsSwimming() && !state->IsFlying() && !state->IsBleedingOut() &&
			       state->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal && !a_player->IsInKillMove() &&
			       !a_player->IsInRagdollState() && OnGround(a_player);
		}

		// the arms are free to part the leaves: weapon and magic put away (not even being drawn), not sneaking, sprinting
		// or staggering
		bool ArmsFree(RE::PlayerCharacter* a_player)
		{
			const auto* state = a_player->AsActorState();
			return state && state->GetWeaponState() == RE::WEAPON_STATE::kSheathed && !a_player->IsSneaking() && !state->IsSprinting() &&
			       !state->IsStaggered();
		}

		bool TorchInLeftHand(RE::PlayerCharacter* a_player)
		{
			const auto* left = a_player->GetEquippedObject(true);
			return left && left->Is(RE::FormType::Light);
		}
	}

	void Init()
	{
		tuning = Settings::Copy();
		tuningRevision = Settings::Revision();
		Clip::Load();
	}

	void Report(const Contact& a_contact)
	{
		if (!a_contact.inside) {
			return;
		}
		sinceInside = 0.0f;
		if (a_contact.shield) {
			sinceShield = 0.0f;
			if (std::abs(a_contact.side) > kSideMargin) {  // straight ahead: the arm stays the one it was
				rightSide = a_contact.side > 0.0f;
			}
		}
	}

	void Update(float a_dt)
	{
		ReadTuning();
		auto* const player = RE::PlayerCharacter::GetSingleton();
		const float dt = std::clamp(a_dt, 0.0f, 0.1f);
		if (!tuning.enabled || !player || !player->Get3D()) {
			Clear();
			return;
		}
		sinceInside += dt;
		sinceShield += dt;

		const auto here = player->GetPosition();
		if (havePos && dt > 0.0f) {
			const float dx = here.x - lastPos.x;
			const float dy = here.y - lastPos.y;
			const float now = std::min(std::sqrt(dx * dx + dy * dy) / dt, 2000.0f);
			speed = Follow(speed, now, 0.15f, dt);
		}
		lastPos = here;
		havePos = true;

		const bool inside = sinceInside <= kHoldInside;
		const bool walking = inside && Walking(player);

		// slowdown: less with a weapon or spell out, or in a fight
		const auto* state = player->AsActorState();
		const bool  fighting = (state && state->IsWeaponDrawn()) || player->IsInCombat();
		const float slowTarget = walking ? (fighting ? tuning.combatSlowdown : tuning.slowdown) : 0.0f;
		slow = Follow(slow, slowTarget, slowTarget > slow ? kSlowIn : kSlowOut, dt);
		if (slow < 1e-4f && slowTarget <= 0.0f) {
			slow = 0.0f;
		}
		factor.store(std::clamp(1.0f - slow, 0.5f, 1.0f));

		// the arms: up while you walk through with your hands free, down when you stop
		const bool  animate = tuning.pushAnimation && Clip::Ready() && walking && ArmsFree(player);
		const float moving = Smooth((speed - kMinSpeed) / (kFullSpeed - kMinSpeed));
		const float target = animate ? moving : 0.0f;
		weight = Follow(weight, target, target > weight ? kFadeIn : kFadeOut, dt);
		if (weight < 1e-3f && target <= 0.0f) {
			weight = 0.0f;
		}
		// your steps are read whenever you walk, so the animation is already in step when you reach the bushes
		tracking = tuning.pushAnimation && Clip::Ready() && Walking(player) && ArmsFree(player);
		poseTime = std::min(poseTime + dt, 0.1f);
		if (!tracking && weight <= 0.0f) {
			Clip::ResetSteps();
		}
		leftArm = !TorchInLeftHand(player);

		// the arm or the hands, and which arm: the one on the plant's side (a torch in the left hand: always the right
		// one). Picked while you are in foliage; the arms going down after keep the last one.
		if (inside) {
			wantShield = sinceShield <= kHoldInside;
		}
		Clip::Mix want{ 0.0f, 0.0f, 0.0f };
		if (wantShield) {
			(rightSide || !leftArm ? want.mirrored : want.branches) = 1.0f;
		} else {
			want.plants = 1.0f;
		}
		if (weight < 0.02f) {
			mix = want;  // nothing on the body yet: straight to it
		} else {
			mix.branches = Follow(mix.branches, want.branches, kSwap, dt);
			mix.mirrored = Follow(mix.mirrored, want.mirrored, kSwap, dt);
			mix.plants = Follow(mix.plants, want.plants, kSwap, dt);
		}

		if (tuning.debugLog && (inside || slow > 0.0f || weight > 0.0f)) {
			logTimer += dt;
			if (logTimer >= 2.0f) {
				logTimer = 0.0f;
				logs::debug("walking through: in foliage {} ({}), speed {:.0f}, slowdown {:.1f}% ({}), animation {:.2f} = branches {:.2f} + mirrored {:.2f} + plants {:.2f}{} ({}); moved {:.0f} of {:.0f} asked",
					inside, wantShield ? (rightSide ? "at your face, on your right" : "at your face, on your left") : "hip high", speed, slow * 100.0f,
					fighting ? "weapon out / fight" : "weapon away", weight, mix.branches, mix.mirrored, mix.plants,
					leftArm ? "" : " (torch: left arm left alone)", Clip::StepInfo(), movedGiven, movedAsked);
				movedAsked = 0.0f;
				movedGiven = 0.0f;
			}
		}
	}

	void Pose()
	{
		auto* const player = RE::PlayerCharacter::GetSingleton();
		const float dt = poseTime;
		poseTime = 0.0f;
		if (!player || (weight <= 0.0f && !tracking)) {
			if (posed) {
				Clip::Release();
				posed = false;
			}
			return;
		}
		auto* const root = player->Get3D(false);
		const float shown = Smooth(weight);
		Clip::Step(root, dt, std::clamp(speed / kWalkSpeed, 0.6f, 1.8f), shown);
		if (weight <= 0.0f) {
			if (posed) {
				Clip::Release();
				posed = false;
			}
			return;
		}
		Clip::Apply(root, shown, leftArm, mix);
		posed = true;
	}

	void Clear()
	{
		if (posed) {
			Clip::Release();
			posed = false;
		}
		sinceInside = 1e3f;
		weight = 0.0f;
		slow = 0.0f;
		poseTime = 0.0f;
		tracking = false;
		sinceShield = 1e3f;
		wantShield = false;
		mix = {};
		Clip::ResetSteps();
		speed = 0.0f;
		havePos = false;
		factor.store(1.0f);
	}

	float SpeedFactor()
	{
		return factor.load(std::memory_order_relaxed);
	}

	// for the debug log (Move, main thread)
	void Moved(float a_asked, float a_given)
	{
		movedAsked += a_asked;
		movedGiven += a_given;
	}
}
