#pragma once

namespace SR
{
	// A player model that turns on the spot in an animation, only in the snapshots of one player. The engine
	// animates no script model in multiplayer.
	class PreviewPlayer
	{
	public:
		int ModelIndex = 0;
		int Weapon = 0;
		int Animation = 0;
		vec3_t Origin{};
		float Yaw = 0;
		int StartTime = 0;

		bool Show(const std::string& model, const float* origin, float yaw, const std::string& weapon,
			const std::string& animation);
		void Hide();
		int Snapshot(entityState_t* entity, clientState_t* client) const;

	private:
		static int FindAnimation(const std::string& name);
	};
}
