#pragma once
#include "Player.hpp"

namespace SR
{
	struct Q3WeaponState;
	struct Q3WeaponEvent;
	struct MonkeyState;

	enum class MovementMode
	{
		COD4,
		Q3,
		Q3CPM,
		CS,
		SMB,
		MKW,
	};

	class PMove
	{
	public:
		class Player *Player = nullptr;
		// Kept behind pointers: the movement headers' CoD4 class would hide the CoD4 demo namespace
		Scope<Q3WeaponState> Weapons;
		Scope<std::vector<Q3WeaponEvent>> WeaponEvents;
		Scope<MonkeyState> Ball;
		// Until when the ball passes through the others, as everyone starts a round on the same spot.
		int BumpFrom = 0;
		bool BallSolid = true;
		// The jump height the client was last told, to predict with
		float SentJumpHeight = -1;

		PMove(class Player *player);
		virtual ~PMove();

		void Initialize();
		static void Register();

		int GetSpeed();
		float GetSpeedScale();
		int GetGravity();
		float GetJumpHeight();
		MovementMode GetMovementMode();
		bool Pose(vec3 &origin, vec3 &angles, int part);
		bool IsBig();
		bool HasQ3Weapons();
		bool IsQ3Cpm();
		bool HasOverbounce();
		bool IsQ3Weapon(int weapon);

		void JumpUpdateSurface(pml_t *pml);
		void Weapon(pmove_t *pm, pml_t *pml);
		static void StockWeapon(pmove_t *pm, pml_t *pml);
		void NotifyWeapons();
		void SyncJumpHeight();
		bool WalkMove(pmove_t *pm, pml_t *pml);
		bool AirMove(pmove_t *pm, pml_t *pml);
		void Bump();
		bool GroundTrace(pmove_t *pm, pml_t *pml);
		bool CrashLand(playerState_s *ps, pml_t *pml);
	};
}
