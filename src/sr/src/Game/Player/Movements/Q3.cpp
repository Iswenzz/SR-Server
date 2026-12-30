#include "Q3.hpp"

#include "Game/Player/PMove.hpp"
#include "Game/Player/Player.hpp"

#define pm_friction 6.0f
#define pm_friction_cpm 8.0f
#define pm_duck_scale 0.25f
#define pm_prone_scale 0.25f
#define pm_accelerate 10.0f
#define pm_accelerate_cpm 15.0f
#define pm_crouch_accelerate 15.0f
#define pm_prone_accelerate 10.0f
#define pm_aircontrol 150.0f
#define pm_airaccelerate 1.0f
#define pm_airstopaccelerate 2.5f
#define pm_strafeaccelerate 70.0f
#define pm_stepsize 18.0f
#define pm_double_jump_cpm 100.0f

#define OVERCLIP 1.001f
#define MAX_CLIP_PLANES 5
#define PM_CLIPTIME 200
#define DOUBLE_JUMP_TIME 400

#define FALL_STEP 0.008 // Quake 3's frame at 125 fps
#define FALL_MAX_STEPS 8192
#define FALL_TOUCHED 262144.0f // Added to the last step of a fall that ran into the floor
#define FALL_MIN_SPEED 10.0
#define FALL_BOUNCE_SPEED 80.0f // Slower ones, off a spawn or a step, do not go straight up
#define FALL_DRIFT 4.0f
#define FALL_GROUNDED 1e9f
#define FALL_STILL_SPEED 5.0f // What the ground friction of one FALL_STEP stops
#define GROUND_DISTANCE 0.25f
#define SURFACE_EPSILON 0.125

namespace SR
{
	void Q3::WalkMove(pmove_tt* pm, pml_tt* pml, bool cpm)
	{
		pm->ps->pm_flags |= PMF_NO_SPRINT;

		Land(pm, pml);

		if (JumpCheck(pm, pml, cpm))
		{
			AirMove(pm, pml, cpm);
			return;
		}
		Friction(pm, pml, cpm ? pm_friction_cpm : pm_friction);

		const float forwardmove = pm->cmd.forwardmove;
		const float rightmove = pm->cmd.rightmove;
		const float scale = CoD4::CmdScale(pm->ps, &pm->cmd);

		// Set the movementDir so clients can rotate the legs for strafing
		SetMovementDir(pm);

		// Project moves down to flat plane
		pml->forward[2] = 0;
		pml->right[2] = 0;

		// Project the pml->forward and pml->right directions onto the ground plane
		ClipVelocity(pml->forward, pml->groundTrace.normal, pml->forward, OVERCLIP);
		ClipVelocity(pml->right, pml->groundTrace.normal, pml->right, OVERCLIP);

		pml->forward = CoD4::Normalize(pml->forward);
		pml->right = CoD4::Normalize(pml->right);

		float speed = static_cast<float>(pm->ps->speed);

		vec3 wishvel;
		for (int i = 0; i < 3; i++)
			wishvel[i] = pml->forward[i] * forwardmove + pml->right[i] * rightmove;

		vec3 wishdir = wishvel;
		float wishspeed = glm::length(wishdir) * scale;
		if (wishspeed > 0.0f)
			wishdir = CoD4::Normalize(wishdir);

		// Clamp the speed lower if ducking
		if ((pm->ps->pm_flags & PMF_DUCKED) && (wishspeed > speed * pm_duck_scale))
			wishspeed = speed * pm_duck_scale;
		// Clamp the speed lower if prone
		else if ((pm->ps->pm_flags & PMF_PRONE) && (wishspeed > speed * pm_prone_scale))
			wishspeed = speed * pm_prone_scale;

		if ((pml->groundTrace.surfaceFlags & SURF_SLICK) || CoD4::InKnockback(pm->ps))
		{
			float accelerate = cpm ? pm_accelerate_cpm : pm_airaccelerate;
			Accelerate(pm->ps, pml, wishdir, wishspeed, accelerate);
			pm->ps->velocity[2] -= static_cast<float>(pm->ps->gravity) * pml->frametime;
		}
		else
		{
			float accelerate = cpm ? pm_accelerate_cpm : pm_accelerate;
			if (pm->ps->pm_flags & PMF_DUCKED)
				accelerate = pm_crouch_accelerate;
			else if (pm->ps->pm_flags & PMF_PRONE)
				accelerate = pm_prone_accelerate;

			AccelerateWalk(wishdir, pml, pm->ps, wishspeed, accelerate);
		}
		float vel = glm::length(pm->ps->velocity);

		// Slide along the ground plane
		ClipVelocity(pm->ps->velocity, pml->groundTrace.normal, pm->ps->velocity, OVERCLIP);

		// Don't decrease velocity when going up or down a slope
		if (vel > 0.0f)
			pm->ps->velocity = CoD4::Normalize(pm->ps->velocity) * vel;

		// Don't do anything if standing still
		if (pm->ps->velocity[0] == 0.0f && pm->ps->velocity[1] == 0.0f)
		{
			// An overbounce straight up has to leave now, CoD4 stops a player who did not move
			if (pm->ps->velocity[2] > FALL_BOUNCE_SPEED)
			{
				pml->groundPlane = false;
				pml->walking = false;
				AirMove(pm, pml, cpm);
			}
			return;
		}

		StepSlideMove(pm, pml, false, cpm);
	}

	void Q3::AirMove(pmove_tt* pm, pml_tt* pml, bool cpm)
	{
		const auto ps = pm->ps;
		float forwardmove, rightmove, wishspeed, scale = 1.0f;
		vec3 wishvel, wishdir;

		StartFall(pm, pml);
		Friction(pm, pml, cpm ? pm_friction_cpm : pm_friction);

		forwardmove = pm->cmd.forwardmove;
		rightmove = pm->cmd.rightmove;

		scale = CoD4::CmdScale(ps, &pm->cmd);
		SetMovementDir(pm);

		pml->forward[2] = 0.0f;
		pml->right[2] = 0.0f;

		pml->forward = CoD4::Normalize(pml->forward);
		pml->right = CoD4::Normalize(pml->right);

		// Determine x and y parts of velocity
		for (int i = 0; i < 2; i++)
			wishvel[i] = pml->forward[i] * forwardmove + pml->right[i] * rightmove;

		wishvel[2] = 0;
		wishdir = wishvel;
		wishspeed = glm::length(wishdir) * scale;
		if (wishspeed > 0.0f)
			wishdir = CoD4::Normalize(wishdir);

		float accel = pm_airaccelerate;
		const float wishspeed2 = wishspeed;

		if (cpm)
		{
			if (glm::dot(ps->velocity, wishdir) < 0)
				accel = pm_airstopaccelerate;

			// if (ps->movementDir == 2 || ps->movementDir == 6)
			if (pm->cmd.forwardmove == 0 && pm->cmd.rightmove != 0)
			{
				if (wishspeed > 30.0f)
					wishspeed = 30.0f;
				accel = pm_strafeaccelerate;
			}
		}
		Accelerate(ps, pml, wishdir, wishspeed, accel);

		if (cpm)
			AirControl(pm, pml, wishdir, wishspeed2);

		if (pml->groundPlane)
			ClipVelocity(ps->velocity, pml->groundTrace.normal, ps->velocity, OVERCLIP);

		StepSlideMove(pm, pml, true, cpm);
		KeepFall(pm);
	}

	static bool Touched(const vec3& fall)
	{
		return fall[2] > FALL_TOUCHED * 0.5f && fall[2] != FALL_GROUNDED;
	}

	// The fall is kept in vLadderVec, which only means something on a ladder: the height and the vertical speed it
	// started with, then the sum of both after the last step. The server sends it, so prediction starts from it and
	// a saved position carries it. A sum that is off means something else moved the player: a new fall.
	static bool SameFall(const playerState_tt* ps, const pml_tt* pml)
	{
		// What a ladder or a spawn left there
		if (glm::dot(ps->vLadderVec, ps->vLadderVec) < 1.01f)
			return false;

		// CoD4 takes up to half the gravity of a step off a player who starts to fall
		const float drift = FALL_DRIFT + static_cast<float>(ps->gravity) * pml->frametime * 0.5f;
		const float sum = ps->vLadderVec[2] - (Touched(ps->vLadderVec) ? FALL_TOUCHED : 0.0f);
		return std::abs(ps->origin[2] + ps->velocity[2] - sum) < drift;
	}

	void Q3::StartFall(pmove_tt* pm, pml_tt* pml)
	{
		const auto ps = pm->ps;
		if (!Player::Get(ps->clientNum)->PMove->HasOverbounce() || ps->pm_flags & PMF_LADDER)
			return;

		vec3& fall = ps->vLadderVec;
		const bool grounded = fall[2] == FALL_GROUNDED;
		if (grounded || Touched(fall) || !SameFall(ps, pml))
		{
			// From the floor itself, which a player stands up to GROUND_DISTANCE above
			if (!grounded || std::abs(ps->origin[2] - fall[0]) > 2.0f * GROUND_DISTANCE)
				fall[0] = ps->origin[2];
			fall[1] = std::nearbyint(ps->velocity[2]); // Whole between two frames of Quake 3
		}
		const float gravity = static_cast<float>(ps->gravity) * pml->frametime;

		// CoD4 can stop a player who starts to fall from rest: at 1000 fps the top of a bounce would not come down
		if (ps->velocity == vec3(0.0f))
			ps->velocity[2] = -0.25f * gravity;

		// The speed this step ends with if nothing is in the way
		fall[2] = ps->velocity[2] - gravity;
	}

	// A step that ran into the floor is a landing, which Land finishes on the next one. The floor has taken a part of
	// the speed by then, so the vector now holds the one it came in with and the one it leaves with. Into anything
	// else, the fall starts over from there.
	void Q3::KeepFall(pmove_tt* pm)
	{
		const auto ps = pm->ps;
		if (!Player::Get(ps->clientNum)->PMove->HasOverbounce() || ps->pm_flags & PMF_LADDER)
			return;

		vec3& fall = ps->vLadderVec;
		bool touched = false;
		if (std::abs(ps->velocity[2] - fall[2]) > 0.5f)
		{
			trace_tt trace = {};
			vec3 point = ps->origin;
			point[2] -= GROUND_DISTANCE;

			PM_playerTrace(pm, &trace, ps->origin, pm->mins, pm->maxs, point, ps->clientNum, pm->tracemask);
			if (trace.fraction == 1.0f || trace.normal[2] < 0.7f)
			{
				fall[0] = ps->origin[2];
				fall[1] = ps->velocity[2];
			}
			else
			{
				const float floor = ps->origin[2] - GROUND_DISTANCE * trace.fraction;
				fall = { fall[2], LandingSpeed(ps, floor, fall[2]), 0.0f };
				touched = true;
			}
		}
		fall[2] = ps->origin[2] + ps->velocity[2] + (touched ? FALL_TOUCHED : 0.0f);
	}

	// Who runs into a hill on the way up has not fallen yet.
	float Q3::LandingSpeed(const playerState_tt* ps, float floor, float speed)
	{
		const vec3& fall = ps->vLadderVec;
		return speed > 0.0f ? 0.0f : FallSpeed(fall[0] - floor, fall[1], static_cast<float>(ps->gravity));
	}

	// Quake 3 overbounces when a frame ends just above the floor without having touched it: the ground is found with
	// the whole speed of the fall left, and WalkMove turns it along the ground or up. Here the height of the fall
	// decides which landings keep it, not the frame rate.
	void Q3::Land(pmove_tt* pm, pml_tt* pml)
	{
		const auto ps = pm->ps;
		vec3& fall = ps->vLadderVec;
		const vec3 normal = pml->groundTrace.normal;
		const float floor = ps->origin[2] - GROUND_DISTANCE * pml->groundTrace.fraction;
		const bool landed = fall[2] != FALL_GROUNDED;
		const bool touched = Touched(fall);
		const float before = touched ? fall[0] : ps->velocity[2];
		float speed = 0.0f;

		if (landed && !(pml->groundTrace.surfaceFlags & SURF_NOOB) && SameFall(ps, pml))
			speed = touched ? fall[1] : LandingSpeed(ps, floor, before);

		fall = { floor, 0.0f, FALL_GROUNDED };
		if (!landed)
			return;

		const bool still = !pm->cmd.forwardmove && !pm->cmd.rightmove
			&& glm::length(vec2(ps->velocity)) < FALL_STILL_SPEED;
		if (still && speed >= -FALL_BOUNCE_SPEED)
			speed = 0.0f;

		if (speed == 0.0f)
		{
			// Without OVERCLIP, whose rest a CPM jump would add to its own speed
			if (glm::dot(ps->velocity, normal) < 0.0f)
				ClipVelocity(ps->velocity, normal, ps->velocity, 1.0f);
		}
		else if (still)
			ps->velocity = { 0.0f, 0.0f, speed };
		else
		{
			ps->velocity += normal * ((before - ps->velocity[2]) / normal[2]);
			ps->velocity[2] = speed;
		}
	}

	// The speed a fall reaches the ground with in frames of 125 fps, 0 when one of them runs into it.
	float Q3::FallSpeed(double height, double velocity, double gravity)
	{
		double gap = height + SURFACE_EPSILON;

		for (int i = 0; i < FALL_MAX_STEPS; i++)
		{
			const double end = velocity - gravity * FALL_STEP;
			const double next = gap + (velocity + end) * 0.5 * FALL_STEP;
			if (next < SURFACE_EPSILON && next < gap)
				return 0.0f;

			gap = next;
			velocity = std::nearbyint(end);
			if (velocity <= FALL_MIN_SPEED && gap - GROUND_DISTANCE < SURFACE_EPSILON)
				return velocity < -FALL_MIN_SPEED ? static_cast<float>(velocity) : 0.0f;
		}
		return 0.0f;
	}

	void Q3::GroundTrace(pmove_tt* pm, pml_tt* pml)
	{
		vec3 point;
		trace_tt trace = {};

		point[0] = pm->ps->origin[0];
		point[1] = pm->ps->origin[1];
		point[2] = pm->ps->origin[2] - 0.25f;

		PM_playerTrace(pm, &trace, pm->ps->origin, pm->mins, pm->maxs, point, pm->ps->clientNum, pm->tracemask);
		pml->groundTrace = trace;

		// Do something corrective if the trace starts in a solid...
		if (trace.allsolid && !CoD4::CorrectAllSolid(pm, pml, &trace))
			return;

		// If the trace didn't hit anything, we are in free fall
		if (trace.fraction == 1.0f)
		{
			CoD4::GroundTraceMissed(pm, pml);
			pml->groundPlane = false;
			pml->walking = false;
			return;
		}
		// Check if getting thrown off the ground
		if (pm->ps->velocity[2] > 0.0f && glm::dot(pm->ps->velocity, trace.normal) > 10.0f)
		{
			// Go into jump animation
			if (pm->cmd.forwardmove >= 0)
				pm->ps->pm_flags &= ~PMF_BACKWARDS_RUN;
			else
				pm->ps->pm_flags |= PMF_BACKWARDS_RUN;

			pm->ps->groundEntityNum = ENTITYNUM_NONE;
			pml->groundPlane = false;
			pml->walking = false;
			return;
		}
		// Slopes that are too steep will not be considered onground
		if (trace.normal[2] < 0.7f)
		{
			pm->ps->groundEntityNum = ENTITYNUM_NONE;
			pml->groundPlane = true;
			pml->walking = false;
			return;
		}
		pml->groundPlane = true;
		pml->walking = true;

		if (pm->ps->groundEntityNum == ENTITYNUM_NONE)
		{
			vec3 velocity = pm->ps->velocity;
			bool hadHardLanding = pm->ps->pm_flags & PMF_TIME_HARDLANDING;

			CoD4::CrashLand(pm->ps, pml);

			CoD4::JumpClearState(pm->ps);
			pm->ps->pm_flags &= ~PMF_TIME_KNOCKBACK;
			pm->ps->pm_time = 0;

			// Undo slowdowns
			pm->ps->velocity = velocity;
			if (!hadHardLanding && (pm->ps->pm_flags & PMF_TIME_HARDLANDING))
				pm->ps->pm_flags &= ~PMF_TIME_HARDLANDING;
		}
		switch (trace.hitType)
		{
		case TRACE_HITTYPE_ENTITY:
			pm->ps->groundEntityNum = trace.hitId;
			break;
		case TRACE_HITTYPE_DYNENT_MODEL:
		case TRACE_HITTYPE_DYNENT_BRUSH:
			pm->ps->groundEntityNum = 1022;
			break;
		default:
			pm->ps->groundEntityNum = 1023;
		}
	}

	// What is left of the double jump timer. A CoD4 jump, like the one off a ladder, leaves the server time it
	// happened at in the same field, which is not a countdown.
	static int DoubleJumpTime(const playerState_tt* ps)
	{
		return ps->jumpTime <= DOUBLE_JUMP_TIME ? ps->jumpTime : 0;
	}

	// https://github.com/xzero450/revolution/blob/8d0b37ba438e65e19d5a5e77f5b9c2076b7900bc/game/bg_promode.c#L303
	void Q3::AirControl(pmove_tt* pm, pml_tt* pml, const vec3& wishdir, float wishspeed)
	{
		const auto ps = pm->ps;

		// Only straight ahead or back, by the keys: movementDir is not updated while crouched or prone.
		if (pm->cmd.rightmove != 0 || wishspeed == 0.0f)
			return;

		const float zspeed = ps->velocity[2];
		ps->velocity[2] = 0.0f;

		const float speed = glm::length(ps->velocity);
		if (speed > 0.0f)
			ps->velocity /= speed;

		const float dot = glm::dot(ps->velocity, wishdir);
		float k = 32.0f * pm_aircontrol * dot * dot * pml->frametime * pm_airaccelerate;

		if (dot > 0)
		{
			for (int i = 0; i < 2; i++)
				ps->velocity[i] = ps->velocity[i] * speed + wishdir[i] * k;

			float len = glm::length(ps->velocity);
			if (len > 0.0f)
				ps->velocity /= len;
		}
		for (int i = 0; i < 2; i++)
			ps->velocity[i] *= speed;
		ps->velocity[2] = zspeed;
	}

	// https://github.com/xzero450/revolution/blob/master/game/bg_pmove.c#L221
	void Q3::Accelerate(playerState_tt* ps, pml_tt* pml, const vec3& wishdir, float wishspeed, float accel)
	{
		const float currentspeed = glm::dot(ps->velocity, wishdir);
		const float addspeed = wishspeed - currentspeed;

		if (addspeed <= 0)
			return;

		float accelspeed = accel * pml->frametime * wishspeed;
		if (accelspeed > addspeed)
			accelspeed = addspeed;

		for (int i = 0; i < 3; i++)
			ps->velocity[i] += accelspeed * wishdir[i];
	}

	void Q3::AccelerateWalk(const vec3& wishdir, pml_tt* pml, playerState_tt* ps, float wishspeed, float accel)
	{
		const float currentspeed = glm::dot(ps->velocity, wishdir);
		const float addspeed = wishspeed - currentspeed;

		if (addspeed <= 0)
			return;

		// Fix for slow prone, crouch & ads movement
		if (ps->viewHeightCurrent == 40.0f || wishspeed < 100.0f)
			wishspeed = 100.0f;
		else if (ps->viewHeightCurrent == 11.0f)
			wishspeed = 80.0f;

		float accelspeed = accel * pml->frametime * wishspeed;
		if (accelspeed > addspeed)
			accelspeed = addspeed;

		for (int i = 0; i < 3; i++)
			ps->velocity[i] += accelspeed * wishdir[i];
	}

	bool Q3::JumpCheck(pmove_tt* pm, pml_tt* pml, bool cpm)
	{
		if (pm->ps->pm_flags & PMF_NO_JUMP)
			return false;
		if (pm->ps->pm_flags & PMF_JUMP_HELD)
			return false;
		if (pm->ps->pm_flags & PMF_MANTLE)
			return false;
		if (pm->ps->pm_type >= PM_DEAD)
			return false;
		if (pm->ps->viewHeightTarget == 11 || pm->ps->viewHeightTarget == 40)
			return false;
		if (!(pm->cmd.buttons & KEY_MASK_JUMP))
			return false;

		float jump_velocity =
			sqrt(2.0f * static_cast<float>(pm->ps->gravity) * svs.clients[pm->ps->clientNum].jumpHeight);
		if (cpm && DoubleJumpTime(pm->ps) > 0)
			jump_velocity += pm_double_jump_cpm;

		pml->groundPlane = false;
		pml->almostGroundPlane = false;
		pml->walking = false;
		pm->ps->pm_flags &= ~(PMF_TIME_HARDLANDING | PMF_TIME_KNOCKBACK);
		pm->ps->pm_flags |= (PMF_JUMPING | PMF_NO_SPRINT);
		pm->ps->pm_time = 0;
		pm->ps->jumpTime = DOUBLE_JUMP_TIME; // Timer is required for clipping and double jump
		pm->ps->groundEntityNum = ENTITYNUM_NONE;
		pm->ps->velocity[2] = cpm && pm->ps->velocity[2] > 0.0f ? pm->ps->velocity[2] + jump_velocity : jump_velocity;
		pm->ps->jumpOriginZ = pm->ps->origin[2];
		return true;
	}

	void Q3::Friction(pmove_tt* pm, pml_tt* pml, float friction)
	{
		// Tick the timer used for clipping and double jump
		if (DoubleJumpTime(pm->ps))
		{
			if (pml->msec < pm->ps->jumpTime)
				pm->ps->jumpTime -= pml->msec;
			else
				pm->ps->jumpTime = 0;
		}
		vec3 vel = pm->ps->velocity;
		if (pml->walking)
			vel[2] = 0.0f; // Ignore slope movement

		const float speed = glm::length(vel);
		if (speed < 1.0f)
		{
			pm->ps->velocity[0] = 0.0f;
			pm->ps->velocity[1] = 0.0f; // Allow sinking underwater

			// No slow-sinking / raising movements
			if (pm->ps->pm_type == PM_SPECTATOR)
				pm->ps->velocity[2] = 0.0f;
			return;
		}
		float drop = 0.0f;
		// Apply ground friction
		if (pml->walking && !(pml->groundTrace.surfaceFlags & SURF_SLICK))
		{
			if (!CoD4::InKnockback(pm->ps))
			{
				const float control = speed < 100.0f ? 100.0f : speed;
				drop += control * friction * pml->frametime;
			}
		}
		// Apply flying friction
		if (pm->ps->pm_type == PM_SPECTATOR)
			drop += (speed * 5.0f * pml->frametime);

		// scale the velocity
		float newspeed = speed - drop;
		if (newspeed < 0)
			newspeed = 0;
		newspeed /= speed;

		for (int i = 0; i < 3; i++)
			pm->ps->velocity[i] *= newspeed;
	}

	void Q3::ClipVelocity(const vec3& in, const vec3& normal, vec3& out, float overbounce)
	{
		float backoff = glm::dot(in, normal);
		if (backoff < 0.0f)
			backoff *= overbounce;
		else
			backoff /= overbounce;

		for (int i = 0; i < 3; i++)
			out[i] = in[i] - (normal[i] * backoff);
	}

	float Q3::PermuteRestrictiveClipPlanes(const vec3& velocity, int planeCount, vec3* planes, int* permutation)
	{
		float parallel[MAX_CLIP_PLANES];

		for (int planeIndex = 0; planeIndex < planeCount; planeIndex++)
		{
			parallel[planeIndex] = glm::dot(velocity, planes[planeIndex]);
			int permutedIndex = planeIndex;
			while (permutedIndex > 0 && parallel[planeIndex] <= parallel[permutation[permutedIndex - 1]])
			{
				permutation[permutedIndex] = permutation[permutedIndex - 1];
				permutedIndex--;
			}
			permutation[permutedIndex] = planeIndex;
		}
		return parallel[permutation[0]];
	}

	bool Q3::SlideMove(pmove_tt* pm, pml_tt* pml, bool gravity)
	{
		const int NUM_BUMPS = 4;

		vec3 planes[MAX_CLIP_PLANES];
		vec3 primal_velocity, clip_velocity, end_velocity, end_clip_velocity;
		vec3 dir, end, end_pos;

		int numplanes, bumpcount, i;
		float time_left, into;
		bool clippedCeiling = false;

		trace_tt trace = {};
		primal_velocity = pm->ps->velocity;

		if (gravity)
		{
			end_velocity = pm->ps->velocity;
			end_velocity[2] -= static_cast<float>(pm->ps->gravity) * pml->frametime;

			pm->ps->velocity[2] = (pm->ps->velocity[2] + end_velocity[2]) * 0.5f;
			primal_velocity[2] = end_velocity[2];

			// Slide along the ground plane
			if (pml->groundPlane)
				ClipVelocity(pm->ps->velocity, pml->groundTrace.normal, pm->ps->velocity, OVERCLIP);
		}
		time_left = pml->frametime;

		// Never turn against the ground plane
		if (pml->groundPlane)
		{
			numplanes = 1;
			planes[0] = pml->groundTrace.normal;
		}
		else
			numplanes = 0;

		// Never turn against original velocity
		float velLen = glm::length(pm->ps->velocity);
		if (velLen > 0.0f)
		{
			planes[numplanes] = pm->ps->velocity / velLen;
			numplanes++;
		}
		for (bumpcount = 0; bumpcount < NUM_BUMPS; bumpcount++)
		{
			// Calculate position we are trying to move to
			end = pm->ps->origin + pm->ps->velocity * time_left;

			// See if we can make it there
			PM_playerTrace(pm, &trace, pm->ps->origin, pm->mins, pm->maxs, end, pm->ps->clientNum, pm->tracemask);

			// Entity is completely trapped in another solid
			if (trace.allsolid)
			{
				// Don't build up falling damage, but allow sideways acceleration
				pm->ps->velocity[2] = 0.0f;
				return true;
			}
			// Actually covered some distance
			if (trace.fraction > 0.0f)
			{
				end_pos = glm::mix(pm->ps->origin, end, trace.fraction);
				pm->ps->origin = end_pos;
			}
			// Moved the entire distance
			if (trace.fraction == 1.0f)
				break;

			// Save entity for contact
			if (trace.hitType == TRACE_HITTYPE_ENTITY)
				PM_AddTouchEnt(pm, trace.hitId);
			time_left -= time_left * trace.fraction;

			if (trace.normal[2] < -0.1f)
				clippedCeiling = true;

			if (numplanes >= MAX_CLIP_PLANES)
			{
				pm->ps->velocity = { 0, 0, 0 };
				return true;
			}
			// If this is the same plane we hit before, clip and nudge velocity out along it,
			// which fixes getting stuck on non-axial planes like wedges
			for (i = 0; i < numplanes; i++)
			{
				if (glm::dot(trace.normal, planes[i]) > 0.999f)
				{
					ClipVelocity(pm->ps->velocity, trace.normal, pm->ps->velocity, OVERCLIP);
					pm->ps->velocity += trace.normal;
					break;
				}
			}
			if (i < numplanes)
				continue;

			planes[numplanes] = trace.normal;
			numplanes++;

			int permutation[MAX_CLIP_PLANES] = {};
			float into = PermuteRestrictiveClipPlanes(pm->ps->velocity, numplanes, planes, permutation);

			if (into < 0.1f)
			{
				if (-into > pml->impactSpeed)
					pml->impactSpeed = -into;

				ClipVelocity(pm->ps->velocity, planes[permutation[0]], clip_velocity, OVERCLIP);
				ClipVelocity(end_velocity, planes[permutation[0]], end_clip_velocity, OVERCLIP);

				for (int j = 1; j < numplanes; j++)
				{
					if (glm::dot(clip_velocity, planes[permutation[j]]) < 0.1f)
					{
						ClipVelocity(clip_velocity, planes[permutation[j]], clip_velocity, OVERCLIP);
						ClipVelocity(end_clip_velocity, planes[permutation[j]], end_clip_velocity, OVERCLIP);

						if (glm::dot(clip_velocity, planes[permutation[0]]) < 0.0f)
						{
							dir = glm::cross(planes[permutation[0]], planes[permutation[j]]);
							float dirLen = glm::length(dir);
							if (dirLen < 0.001f)
							{
								pm->ps->velocity = { 0, 0, 0 };
								return true;
							}
							dir /= dirLen;
							float d = glm::dot(dir, pm->ps->velocity);
							clip_velocity = dir * d;
							d = glm::dot(dir, end_velocity);
							end_clip_velocity = dir * d;

							for (int k = 1; k < numplanes; k++)
							{
								if (k != j && glm::dot(clip_velocity, planes[permutation[k]]) < 0.1f)
								{
									pm->ps->velocity = { 0, 0, 0 };
									return true;
								}
							}
						}
					}
				}
				pm->ps->velocity = clip_velocity;
				end_velocity = end_clip_velocity;
			}
		}
		if (gravity)
			pm->ps->velocity = end_velocity;

		// Clipping
		if (DoubleJumpTime(pm->ps) > DOUBLE_JUMP_TIME - PM_CLIPTIME && !clippedCeiling)
			pm->ps->velocity = primal_velocity;

		return bumpcount != 0;
	}

	void Q3::StepSlideMove(pmove_tt* pm, pml_tt* pml, bool gravity, bool cpm)
	{
		trace_tt trace = {};
		vec3 start_o, start_v, endpos;
		vec3 down_o, down_v;
		vec3 up, down;

		if (pm->ps->pm_flags & PMF_LADDER)
		{
			trace.allsolid = false;
			CoD4::JumpClearState(pm->ps);
		}
		else if (pml->groundPlane)
			trace.allsolid = true;
		else
		{
			trace.allsolid = false;
			if (pm->ps->pm_flags & PMF_JUMPING && pm->ps->pm_time)
				CoD4::JumpClearState(pm->ps);
		}
		start_o = pm->ps->origin;
		start_v = pm->ps->velocity;

		// We got exactly where we wanted to go first try
		if (!SlideMove(pm, pml, gravity))
			return;

		down = start_o;
		down[2] -= pm_stepsize;

		PM_playerTrace(pm, &trace, start_o, pm->mins, pm->maxs, down, pm->ps->clientNum, pm->tracemask);
		up = { 0, 0, 1 };

		// Never step up when you still have up velocity, except CPM which allows a slow rise,
		// 25 frames of gravity at Defrag's fixed 8 ms step, so ledges catch near the apex
		const float stepVelocity = cpm ? 25.0f * static_cast<float>(pm->ps->gravity) * 0.008f : 0.0f;
		if (pm->ps->velocity[2] > stepVelocity && (trace.fraction == 1.0f || glm::dot(trace.normal, up) < 0.7f))
			return;

		down_o = pm->ps->origin;
		down_v = pm->ps->velocity;
		up = start_o;
		up[2] += pm_stepsize;

		// Test the player position if they were a stepheight higher
		PM_playerTrace(pm, &trace, start_o, pm->mins, pm->maxs, up, pm->ps->clientNum, pm->tracemask);
		endpos = glm::mix(start_o, up, trace.fraction);

		// Can't step up
		if (trace.allsolid)
			return;
		float stepSize = endpos[2] - start_o[2];

		// Try slidemove from this position
		pm->ps->origin = endpos;
		pm->ps->velocity = start_v;

		SlideMove(pm, pml, gravity);

		// Push down the final amount
		down = pm->ps->origin;
		down[2] -= stepSize;

		PM_playerTrace(pm, &trace, pm->ps->origin, pm->mins, pm->maxs, down, pm->ps->clientNum, pm->tracemask);
		endpos = glm::mix(pm->ps->origin, down, trace.fraction);

		if (!trace.allsolid)
			pm->ps->origin = endpos;

		if (trace.fraction < 1.0f)
		{
			// CoD4 bounce
			if (!trace.walkable && trace.normal[2] >= 0.30000001f && (pm->ps->pm_flags & PMF_JUMPING)
				&& pm->ps->jumpOriginZ > pm->ps->origin[2])
			{
				pm->ps->velocity[2] *= 0.9f; // Tweak bounce velocity
				CoD4::ProjectVelocity(pm->ps->velocity, trace.normal, pm->ps->velocity);
				CoD4::JumpClearState(pm->ps); // Prevent double bounce
				return;
			}
			ClipVelocity(pm->ps->velocity, trace.normal, pm->ps->velocity, OVERCLIP);
		}
	}

	// https://github.com/ZdrytchX/GPP-1-1/blob/master/src/game/bg_pmove.c#L499
	void Q3::SetMovementDir(pmove_tt* pm)
	{
		// Don't set dir when proned or crouched
		if (pm->ps->viewHeightCurrent == 11.0f || pm->ps->viewHeightCurrent == 40.0f)
			return;
		if (pm->cmd.forwardmove || pm->cmd.rightmove)
		{
			if (pm->cmd.rightmove == 0 && pm->cmd.forwardmove > 0)
				pm->ps->movementDir = 0; // Forward
			else if (pm->cmd.rightmove < 0 && pm->cmd.forwardmove > 0)
				pm->ps->movementDir = 1; // Strafe Forward Left
			else if (pm->cmd.rightmove < 0 && pm->cmd.forwardmove == 0)
				pm->ps->movementDir = 2; // Left
			else if (pm->cmd.rightmove < 0 && pm->cmd.forwardmove < 0)
				pm->ps->movementDir = 3; // Strafe Backwards Left
			else if (pm->cmd.rightmove == 0 && pm->cmd.forwardmove < 0)
				pm->ps->movementDir = 4; // Backward
			else if (pm->cmd.rightmove > 0 && pm->cmd.forwardmove < 0)
				pm->ps->movementDir = 5; // Strafe Backwards Right
			else if (pm->cmd.rightmove > 0 && pm->cmd.forwardmove == 0)
				pm->ps->movementDir = 6; // Right
			else if (pm->cmd.rightmove > 0 && pm->cmd.forwardmove > 0)
				pm->ps->movementDir = 7; // Strafe Forward Right
			return;
		}
		// If they aren't actively going directly sideways
		// change the animation to the diagonal so they don't stop too crooked
		if (pm->ps->movementDir == 2)
			pm->ps->movementDir = 1;
		else if (pm->ps->movementDir == 6)
			pm->ps->movementDir = 7;
	}
}
