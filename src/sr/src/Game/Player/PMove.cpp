#include "PMove.hpp"
#include "Player.hpp"

#include "Movements/CS.hpp"
#include "Movements/Monkey.hpp"
#include "Movements/Q3.hpp"
#include "Movements/Q3Weapons.hpp"
#include "Movements/Racer.hpp"
#include "Q3WeaponWorld.hpp"

namespace SR
{
	PMove::PMove(class Player *player)
	{
		Player = player;
		Weapons = CreateScope<Q3WeaponState>();
		WeaponEvents = CreateScope<Q3WeaponEvents>();
		Ball = CreateScope<MonkeyState>();
	}

	PMove::~PMove()
	{
	}

	void PMove::Initialize()
	{
		Player->ps->speed = g_speed->integer;
		Player->ps->gravity = static_cast<int>(g_gravity->value);
		Player->cl->jumpHeight = jump_height->value;

		*Weapons = {};
		*Ball = {};
		BumpFrom = svs.time + 5000;
		BallSolid = true;
		WeaponEvents->clear();
	}

	void PMove::Register()
	{
		// In the systeminfo, where IW3SR looks for it before predicting the Q3 weapons.
		Cvar_RegisterBool("sr_q3weapons", qtrue, CVAR_SYSTEMINFO | CVAR_ROM,
			"Simulates the Q3CPMW rocket and plasma in pmove");

		// In the systeminfo too: the stat a minigame's movement is told by means nothing on another server.
		Cvar_RegisterBool("sr_movements", qtrue, CVAR_SYSTEMINFO | CVAR_ROM,
			"Moves the players of the racing and ball minigames their own way");
	}

	int PMove::GetSpeed()
	{
		return Player->ps->speed;
	}

	float PMove::GetSpeedScale()
	{
		return Player->ps->moveSpeedScaleMultiplier;
	}

	int PMove::GetGravity()
	{
		return Player->ps->gravity;
	}

	float PMove::GetJumpHeight()
	{
		return Player->cl->jumpHeight;
	}

	// A minigame that moves its players its own way says so in a stat of its own, over the mode they chose.
	MovementMode PMove::GetMovementMode()
	{
		switch (SV_GetClientStat(Player->ps->clientNum, 1701)) // sr_movement
		{
		case 1:
			return MovementMode::MKW;
		case 2:
			return MovementMode::SMB;
		}

		switch (SV_GetClientStat(Player->ps->clientNum, 1700)) // sr_mode
		{
		case 1: // 190
		case 2: // 210
			return MovementMode::COD4;
		case 3: // Q3
			return MovementMode::Q3;
		case 4: // Q3CPM
		case 5: // Q3CPMW
			return MovementMode::Q3CPM;
		case 6: // CS
		case 7: // Portal
			return MovementMode::CS;
		}
		return MovementMode::COD4;
	}

	// Grown by a mega mushroom, which the racing minigame says in a stat of its own.
	bool PMove::IsBig()
	{
		return SV_GetClientStat(Player->ps->clientNum, 1702) == 1; // sr_size
	}

	bool PMove::HasQ3Weapons()
	{
		const int mode = SV_GetClientStat(Player->ps->clientNum, 1700); // sr_mode
		return mode >= 3 && mode <= 5; // Q3, Q3CPM, Q3CPMW
	}

	bool PMove::IsQ3Cpm()
	{
		const int mode = SV_GetClientStat(Player->ps->clientNum, 1700); // sr_mode
		return mode == 4 || mode == 5;
	}

	// Racers use the Q3 air move too, without its overbounces.
	bool PMove::HasOverbounce()
	{
		const MovementMode mode = GetMovementMode();
		return mode == MovementMode::Q3 || mode == MovementMode::Q3CPM;
	}

	bool PMove::IsQ3Weapon(int weapon)
	{
		const WeaponDef *def = BG_GetWeaponDef(weapon);
		return def && Q3Weapons::Find(def->szInternalName) >= 0;
	}

	void PMove::JumpUpdateSurface(pml_t *pml)
	{
		Player->SurfaceFlags = pml->groundTrace.surfaceFlags;
	}

	// Runs PM_Weapon, then launches a Q3 missile when it fired a Q3 weapon.
	void PMove::Weapon(pmove_t *pm, pml_t *pml)
	{
		auto *qpm = reinterpret_cast<pmove_tt *>(pm);
		const int weaponTime = qpm->ps->weaponTime;
		const int sequence = qpm->ps->eventSequence;

		StockWeapon(pm, pml);

		if (!HasQ3Weapons())
			return;

		Q3Weapons::Switch(qpm->ps, IsQ3Cpm());
		if (!Q3Weapons::Fired(qpm->ps, sequence))
			return;

		const WeaponDef *def = BG_GetWeaponDef(qpm->ps->weapon);
		const int weapon = def ? Q3Weapons::Find(def->szInternalName) : -1;
		if (weapon >= 0)
			Q3Weapons::Fire(qpm, reinterpret_cast<pml_tt *>(pml), *Weapons, weapon, weaponTime, IsQ3Cpm(),
				WeaponEvents.get());
	}

	void PMove::StockWeapon(pmove_t *pm, pml_t *pml)
	{
		PM_Weapon(reinterpret_cast<pmove_tt *>(pm), reinterpret_cast<pml_tt *>(pml));
	}

	// Hands the missile events to the world and GSC once per server frame, outside pmove, so script never runs
	// mid-move.
	void PMove::NotifyWeapons()
	{
		if (WeaponEvents->empty())
			return;

		Q3WeaponWorld::Events(Player->ps->clientNum, *WeaponEvents, level.time - Player->ps->commandTime, false);

		gentity_t *ent = SV_GentityNum(Player->ps->clientNum);
		const int explode = SL_FindString("q3_explode");

		for (const Q3WeaponEvent &event : *WeaponEvents)
		{
			const char *item = Q3Weapons::Defs[event.weapon].item;
			const vec3_t origin = { event.origin[0], event.origin[1], event.origin[2] };

			if (event.type == Q3WeaponEventType::Explode && explode)
			{
				if (event.hitEnt != ENTITYNUM_NONE)
					Scr_AddEntity(SV_GentityNum(event.hitEnt));
				else
					Scr_AddUndefined();
				Scr_AddString(item);
				Scr_AddVector(origin);
				Scr_Notify(ent, static_cast<unsigned short>(explode), 3);
			}
		}
		WeaponEvents->clear();
	}

	// The jump height is a server value per player but a plain dvar to the client. The spawn sets it more than once,
	// so only what a server frame ends with is sent.
	void PMove::SyncJumpHeight()
	{
		if (Player->cl->jumpHeight == SentJumpHeight)
			return;

		SentJumpHeight = Player->cl->jumpHeight;
		SV_SendServerCommandNoLoss(Player->cl, "v jump_height \"%g\"", SentJumpHeight);
	}

	bool PMove::WalkMove(pmove_t *pm, pml_t *pml)
	{
		switch (GetMovementMode())
		{
		case MovementMode::Q3:
			Q3::WalkMove(reinterpret_cast<pmove_tt *>(pm), reinterpret_cast<pml_tt *>(pml), false);
			return true;
		case MovementMode::Q3CPM:
			Q3::WalkMove(reinterpret_cast<pmove_tt *>(pm), reinterpret_cast<pml_tt *>(pml), true);
			return true;
		case MovementMode::CS:
			CS::WalkMove(reinterpret_cast<pmove_tt *>(pm), reinterpret_cast<pml_tt *>(pml));
			return true;
		case MovementMode::SMB:
			Monkey::Move(reinterpret_cast<pmove_tt *>(pm), reinterpret_cast<pml_tt *>(pml), *Ball);
			Bump();
			return true;
		case MovementMode::MKW:
			Racer::WalkMove(reinterpret_cast<pmove_tt *>(pm), reinterpret_cast<pml_tt *>(pml), IsBig());
			return true;
		}
		return false;
	}

	bool PMove::AirMove(pmove_t *pm, pml_t *pml)
	{
		switch (GetMovementMode())
		{
		case MovementMode::Q3:
			Q3::AirMove(reinterpret_cast<pmove_tt *>(pm), reinterpret_cast<pml_tt *>(pml), false);
			return true;
		case MovementMode::Q3CPM:
			Q3::AirMove(reinterpret_cast<pmove_tt *>(pm), reinterpret_cast<pml_tt *>(pml), true);
			return true;
		case MovementMode::CS:
			CS::AirMove(reinterpret_cast<pmove_tt *>(pm), reinterpret_cast<pml_tt *>(pml));
			return true;
		case MovementMode::SMB:
			Monkey::Move(reinterpret_cast<pmove_tt *>(pm), reinterpret_cast<pml_tt *>(pml), *Ball);
			Bump();
			return true;
		case MovementMode::MKW:
			Racer::AirMove(reinterpret_cast<pmove_tt *>(pm), reinterpret_cast<pml_tt *>(pml), IsBig());
			return true;
		}
		return false;
	}

	bool PMove::GroundTrace(pmove_t *pm, pml_t *pml)
	{
		if (HasQ3Weapons())
		{
			Weapons->hitPlayers = Player->Q3HitPlayers;
			Q3Weapons::Detonate(reinterpret_cast<pmove_tt *>(pm), *Weapons, IsQ3Cpm(), WeaponEvents.get());
		}
		else
			Weapons->count = 0;

		if (GetMovementMode() != MovementMode::SMB)
			Ball->Running = false;

		switch (GetMovementMode())
		{
		case MovementMode::Q3:
		case MovementMode::Q3CPM:
		case MovementMode::MKW:
			Q3::GroundTrace(reinterpret_cast<pmove_tt *>(pm), reinterpret_cast<pml_tt *>(pml));
			return true;
		case MovementMode::CS:
			CS::GroundTrace(reinterpret_cast<pmove_tt *>(pm), reinterpret_cast<pml_tt *>(pml));
			return true;
		case MovementMode::SMB:
			Monkey::GroundTrace(reinterpret_cast<pmove_tt *>(pm), reinterpret_cast<pml_tt *>(pml), *Ball);
			return true;
		}
		return false;
	}

	// Every other ball in play that this one ran into, both knocked apart once both are 5 seconds past a spawn
	// and neither has been let through (at the goal). Only the server sees them all; a client takes the change
	// from its playerstate, as it takes any push.
	void PMove::Bump()
	{
		if (svs.time < BumpFrom || !BallSolid)
			return;
		for (const Ref<class Player> &other : SR::Player::List)
		{
			if (!other || other.get() == Player || !other->ps || !other->PMove || other->ps->pm_type != PM_NORMAL
				|| other->PMove->GetMovementMode() != MovementMode::SMB || svs.time < other->PMove->BumpFrom
				|| !other->PMove->BallSolid)
				continue;

			const vec3 speed = Monkey::Bump(*Ball, *other->PMove->Ball);
			for (int i = 0; i < 3; i++)
			{
				Player->ps->velocity[i] += speed[i];
				other->ps->velocity[i] -= speed[i];
			}
		}
	}

	// Where what the player rides is and how it is turned, or with part 1 whoever stands inside it. Nothing,
	// on foot.
	bool PMove::Pose(vec3 &origin, vec3 &angles, int part)
	{
		switch (GetMovementMode())
		{
		case MovementMode::SMB:
			return part <= 1 && Monkey::Pose(*Ball, origin, angles, part == 1);
		default:
			return false;
		}
	}

	bool PMove::CrashLand(playerState_s *ps, pml_t *pml)
	{
		return false;
	}
}
