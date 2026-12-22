#include "CS.hpp"

#define sv_maxspeed 250.0f
#define sv_stopspeed 80.0f
#define sv_friction 5.5f
#define sv_accelerate 10.0f
#define sv_airaccelerate 150.0f
#define sv_airspeedcap 30.0f
#define sv_stepsize 18.0f
#define sv_air_tick_ms 10

#define SURF_SLOPE_NORMAL 0.7f
#define OVERCLIP 1.001f
#define MAX_CLIP_PLANES 5

namespace SR
{
	void CS::WalkMove(pmove_tt* pm, pml_tt* pml)
	{
		pm->ps->pm_flags |= PMF_NO_SPRINT;

		if (JumpCheck(pm, pml))
		{
			AirMove(pm, pml);
			return;
		}
		Friction(pm, pml);

		const float scale = CoD4::CmdScale(pm->ps, &pm->cmd);
		const float forwardmove = pm->cmd.forwardmove * scale;
		const float rightmove = pm->cmd.rightmove * scale;

		// Project moves down to flat plane
		pml->forward[2] = 0;
		pml->right[2] = 0;

		// Project the pml->forward and pml->right directions onto the ground plane
		ClipVelocity(pml->forward, pml->groundTrace.normal, pml->forward, OVERCLIP);
		ClipVelocity(pml->right, pml->groundTrace.normal, pml->right, OVERCLIP);

		pml->forward = CoD4::Normalize(pml->forward);
		pml->right = CoD4::Normalize(pml->right);

		vec3 wishvel;
		for (int i = 0; i < 2; i++)
			wishvel[i] = pml->forward[i] * forwardmove + pml->right[i] * rightmove;
		wishvel[2] = 0.0f;

		vec3 wishdir = wishvel;
		float wishspeed = glm::length(wishdir);
		if (wishspeed > 0.0f)
			wishdir = CoD4::Normalize(wishdir);

		if (wishspeed > sv_maxspeed)
		{
			wishvel *= sv_maxspeed / wishspeed;
			wishspeed = sv_maxspeed;
		}
		Accelerate(wishdir, wishspeed, pm->ps, pml);
		StepSlideMove(pm, pml, false);
	}

	void CS::AirMove(pmove_tt* pm, pml_tt* pml)
	{
		const float scale = CoD4::CmdScale(pm->ps, &pm->cmd);
		const float forwardmove = pm->cmd.forwardmove * scale;
		const float rightmove = pm->cmd.rightmove * scale;

		pml->forward[2] = 0.0f;
		pml->right[2] = 0.0f;
		pml->forward = CoD4::Normalize(pml->forward);
		pml->right = CoD4::Normalize(pml->right);

		// Determine x and y parts of velocity
		vec3 wishvel;
		for (int i = 0; i < 2; i++)
			wishvel[i] = pml->forward[i] * forwardmove + pml->right[i] * rightmove;

		wishvel[2] = 0;
		vec3 wishdir = wishvel;
		float wishspeed = glm::length(wishdir);
		if (wishspeed > 0.0f)
			wishdir /= wishspeed;

		if (wishspeed != 0 && (wishspeed > sv_maxspeed))
		{
			wishvel *= sv_maxspeed / wishspeed;
			wishspeed = sv_maxspeed;
		}
		// Fixed tick rate for air accel
		const int tick = pm->cmd.serverTime / sv_air_tick_ms;
		const int oldtick = (pm->cmd.serverTime - pml->msec) / sv_air_tick_ms;

		if (tick != oldtick)
		{
			const float saved = pml->frametime;
			pml->frametime = static_cast<float>((tick - oldtick) * sv_air_tick_ms) / 1000.0f;
			AirAccelerate(wishdir, wishspeed, pm->ps, pml);
			pml->frametime = saved;
		}
		StepSlideMove(pm, pml, true);
		TryPlayerMove(pm, pml);
	}

	void CS::GroundTrace(pmove_tt* pm, pml_tt* pml)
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
			pml->almostGroundPlane = false;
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
			pml->almostGroundPlane = false;
			pml->walking = false;
			return;
		}
		// Slopes that are too steep will not be considered onground. The capsule's rounded bottom
		// tilts the normal on terrain edges, which the engine still flags walkable
		if (!trace.walkable && trace.normal[2] < SURF_SLOPE_NORMAL)
		{
			pm->ps->groundEntityNum = ENTITYNUM_NONE;
			pml->groundPlane = false;
			pml->almostGroundPlane = false;
			pml->walking = false;
			CoD4::JumpClearState(pm->ps);
			return;
		}
		pml->groundPlane = true;
		pml->almostGroundPlane = true;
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

		PM_AddTouchEnt(pm, pm->ps->groundEntityNum);
	}

	bool CS::JumpCheck(pmove_tt* pm, pml_tt* pml)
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

		pml->groundPlane = false;
		pml->almostGroundPlane = false;
		pml->walking = false;
		pm->ps->pm_flags &= ~(PMF_TIME_HARDLANDING | PMF_TIME_KNOCKBACK);
		pm->ps->pm_flags |= (PMF_JUMPING | PMF_NO_SPRINT);
		pm->ps->pm_time = 0;
		pm->ps->groundEntityNum = ENTITYNUM_NONE;
		pm->ps->velocity[2] = pm->ps->velocity[2] > 0.0f ? pm->ps->velocity[2] + jump_velocity : jump_velocity;
		pm->ps->jumpOriginZ = pm->ps->origin[2];
		return true;
	}

	void CS::Friction(pmove_tt* pm, pml_tt* pml)
	{
		float speed = glm::length(pm->ps->velocity);

		if (speed < 1.0f)
		{
			pm->ps->velocity[0] = 0.0f;
			pm->ps->velocity[1] = 0.0f;
			return;
		}
		float drop = 0.0f;

		if (pml->walking)
		{
			float control = speed < sv_stopspeed ? sv_stopspeed : speed;
			drop += control * sv_friction * pml->frametime;
		}
		float newspeed = speed - drop;
		if (newspeed < 0.0f)
			newspeed = 0.0f;

		newspeed /= speed;
		pm->ps->velocity *= newspeed;
	}

	void CS::Accelerate(const vec3& wishdir, float wishspeed, playerState_tt* ps, pml_tt* pml)
	{
		const float currentspeed = glm::dot(ps->velocity, wishdir);
		const float addspeed = wishspeed - currentspeed;

		if (addspeed <= 0.0f)
			return;

		float accelspeed = sv_accelerate * pml->frametime * wishspeed;
		if (accelspeed > addspeed)
			accelspeed = addspeed;

		ps->velocity += wishdir * accelspeed;
	}

	void CS::AirAccelerate(const vec3& wishdir, float wishspeed, playerState_tt* ps, pml_tt* pml)
	{
		float wishspeed2 = wishspeed;

		if (wishspeed2 > sv_airspeedcap)
			wishspeed2 = sv_airspeedcap;

		const float currentspeed = glm::dot(ps->velocity, wishdir);
		const float addspeed = wishspeed2 - currentspeed;

		if (addspeed > 0)
		{
			float accelspeed = pml->frametime * sv_airaccelerate * wishspeed;
			if (accelspeed > addspeed)
				accelspeed = addspeed;

			for (int i = 0; i < 3; i++)
				ps->velocity[i] += wishdir[i] * accelspeed;
		}
	}

	void CS::TryPlayerMove(pmove_tt* pm, pml_tt* pml)
	{
		vec3 end;
		trace_tt trace = {};
		const auto ps = pm->ps;

		if (!glm::length(ps->velocity))
			return;

		end = ps->origin + ps->velocity * pml->frametime;
		PM_playerTrace(pm, &trace, ps->origin, pm->mins, pm->maxs, end, ps->clientNum, pm->tracemask);

		if (trace.fraction == 1.0f)
			return;

		if (trace.normal[2] > SURF_SLOPE_NORMAL)
			return;

		if (!trace.walkable && trace.normal[2] < 0.30000001f)
			return;

		// CoD4 bounce
		if (!trace.walkable && trace.normal[2] >= 0.30000001f && (ps->pm_flags & PMF_JUMPING)
			&& ps->jumpOriginZ > ps->origin[2])
		{
			ps->velocity[2] *= 0.9f;
			CoD4::ProjectVelocity(ps->velocity, trace.normal, ps->velocity);
			CoD4::JumpClearState(ps);
			return;
		}
		ClipVelocity(ps->velocity, trace.normal, ps->velocity, OVERCLIP);
	}

	void CS::ClipVelocity(const vec3& in, const vec3& normal, vec3& out, float overbounce)
	{
		// Determine how far along plane to slide based on incoming direction.
		const float backoff = glm::dot(in, normal) * overbounce;

		for (int i = 0; i < 3; i++)
			out[i] = in[i] - (normal[i] * backoff);

		// Iterate once to make sure we aren't still moving through the plane
		const float adjust = glm::dot(out, normal);
		if (adjust < 0.0f)
			out -= normal * adjust;
	}

	float CS::PermuteRestrictiveClipPlanes(const vec3& velocity, int planeCount, vec3* planes, int* permutation)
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

	bool CS::SlideMove(pmove_tt* pm, pml_tt* pml, bool gravity)
	{
		const int NUM_BUMPS = 4;

		vec3 planes[MAX_CLIP_PLANES];
		vec3 primal_velocity, clip_velocity, end_velocity, end_clip_velocity;
		vec3 dir, end, end_pos;

		int numplanes, bumpcount, i;
		float time_left, into;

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

		return bumpcount != 0;
	}

	void CS::StepSlideMove(pmove_tt* pm, pml_tt* pml, bool gravity)
	{
		vec3 vecPos = pm->ps->origin;
		vec3 vecVel = pm->ps->velocity;

		// Slide move down first
		SlideMove(pm, pml, gravity);

		// Save down results
		vec3 vecDownPos = pm->ps->origin;
		vec3 vecDownVel = pm->ps->velocity;

		// Reset to original
		pm->ps->origin = vecPos;
		pm->ps->velocity = vecVel;

		// Move up a step height
		vec3 vecEndPos = vecPos;
		vecEndPos[2] += sv_stepsize;

		trace_tt trace = {};
		PM_playerTrace(pm, &trace, vecPos, pm->mins, pm->maxs, vecEndPos, pm->ps->clientNum, pm->tracemask);

		// Starting in solid still steps up, as in stock, so a player sunk into the floor pops out of it
		if (!trace.allsolid)
			pm->ps->origin = glm::mix(vecPos, vecEndPos, trace.fraction);

		const float stepSize = pm->ps->origin[2] - vecPos[2];

		// Slide move up
		SlideMove(pm, pml, false);

		// Push down the amount that was actually stepped up
		vecEndPos = pm->ps->origin;
		vecEndPos[2] -= stepSize;

		trace = {};
		PM_playerTrace(pm, &trace, pm->ps->origin, pm->mins, pm->maxs, vecEndPos, pm->ps->clientNum, pm->tracemask);
		if (!trace.allsolid)
			pm->ps->origin = glm::mix(pm->ps->origin, vecEndPos, trace.fraction);

		// Save up results
		vec3 vecUpPos = pm->ps->origin;
		vec3 vecUpVel = pm->ps->velocity;

		// Pick the move that went farther horizontally
		float downDist = (vecDownPos[0] - vecPos[0]) * (vecDownPos[0] - vecPos[0])
			+ (vecDownPos[1] - vecPos[1]) * (vecDownPos[1] - vecPos[1]);
		float upDist = (vecUpPos[0] - vecPos[0]) * (vecUpPos[0] - vecPos[0])
			+ (vecUpPos[1] - vecPos[1]) * (vecUpPos[1] - vecPos[1]);

		// A step-up blocked by a ceiling lands back on the floor it started from, which would
		// cancel the rise and pin the player there
		const bool stepLostHeight = vecVel[2] > 0.0f && vecDownPos[2] > vecUpPos[2];

		if (downDist > upDist || stepLostHeight || (!trace.walkable && trace.normal[2] < SURF_SLOPE_NORMAL))
		{
			pm->ps->origin = vecDownPos;
			pm->ps->velocity = vecDownVel;
		}
		else
		{
			pm->ps->origin = vecUpPos;
			pm->ps->velocity[0] = vecUpVel[0];
			pm->ps->velocity[1] = vecUpVel[1];
			pm->ps->velocity[2] = vecDownVel[2];
		}
	}
}
