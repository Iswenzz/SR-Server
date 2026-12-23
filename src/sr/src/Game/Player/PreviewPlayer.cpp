#include "PreviewPlayer.hpp"

#include "Game/Demo/GhostPlayer.hpp"

IZ_C
{
	int G_ModelIndex(const char *name);
}

namespace SR
{
	namespace
	{
		constexpr float TurnSpeed = 60.0f; // Degrees a second

		// The legs of a standing player trail its turn by up to 20 degrees, then snap. With this flag they
		// follow it, which is all a client reads it for.
		constexpr int LegsFollowFlag = 0x8000;

		// The animations at the start of animScriptData, as _bg_animation_mp.asm reads them. The struct commented out in
		// bg_public.h is the client's, with padding this one does not have.
		constexpr int AnimationSize = 96;
		constexpr int AnimationNameSize = 64;
		constexpr int AnimationMax = 512;
	}

	// The index of an animation of playeranim.script, -1 when it has none by that name.
	int PreviewPlayer::FindAnimation(const std::string &name)
	{
		const byte *data = level_bgs.animScriptData;
		unsigned int count = 0;
		std::memcpy(&count, data + AnimationMax * AnimationSize, sizeof(count));

		for (unsigned int i = 0; i < count && i < AnimationMax; i++)
		{
			if (!Q_stricmpn(reinterpret_cast<const char *>(data + i * AnimationSize), name.c_str(), AnimationNameSize))
				return static_cast<int>(i);
		}
		return -1;
	}

	// The turn goes on from one model to the next. False without a free client slot or the animation.
	bool PreviewPlayer::Show(const std::string &model, const float *origin, float yaw, const std::string &weapon,
		const std::string &animation)
	{
		const int index = FindAnimation(animation);
		if (index < 0 || GhostPlayer::Slot() < 0)
		{
			Hide();
			return false;
		}
		if (!ModelIndex)
			StartTime = svs.time;

		ModelIndex = G_ModelIndex(model.c_str());
		Weapon = G_GetWeaponIndexForName(weapon.c_str());
		Animation = index;
		VectorCopy(origin, Origin);
		Yaw = yaw;
		return true;
	}

	void PreviewPlayer::Hide()
	{
		ModelIndex = 0;
	}

	// The entity and the client of the slot returned, or -1 without a preview.
	int PreviewPlayer::Snapshot(entityState_t *entity, clientState_t *client) const
	{
		const int slot = ModelIndex ? GhostPlayer::Slot() : -1;
		if (slot < 0)
			return -1;

		playerState_t ps = {};
		ps.clientNum = slot;
		ps.eFlags = LegsFollowFlag;
		ps.groundEntityNum = ENTITYNUM_WORLD;
		ps.legsAnim = Animation;
		ps.torsoAnim = Animation;
		VectorCopy(Origin, ps.origin);
		ps.viewangles[YAW] = AngleNormalize180(Yaw + std::fmod((svs.time - StartTime) * 0.001f * TurnSpeed, 360.0f));

		*entity = {};
		entity->number = slot;
		BG_PlayerStateToEntityState(&ps, entity, qfalse, 1);
		entity->eType = ET_PLAYER;
		entity->weapon = Weapon;

		*client = {};
		client->clientIndex = slot;
		client->modelindex = ModelIndex;
		// Any other number seats them in the vehicle of that entity
		client->attachedVehEntNum = ENTITYNUM_NONE;
		return slot;
	}
}
