#pragma once
#include "Base.hpp"

#include "Game/Player/Movements/CoD4.hpp"

// clang-format off
#include <CoD4DM1/Demo/Demo.hpp>
#include <CoD4DM1/API/DemoReader.hpp>
// clang-format on

#define DEMO_MAX_CONFIGSTRINGS 2 * 2442

namespace SR
{
	using DemoEntities = std::map<int, entityState_t>;

	// Kept for every snapshot of every demo of the map, so it holds only what playback reads. Frames share their
	// movers until one of them changes.
	struct DemoFrame
	{
		bool valid = false;
		playerStateBase_tt ps{};
		int time = 0;
		int fps = 0;
		std::vector<std::string> chat;
		Ref<const DemoEntities> entities;
		int velocity = 0;
		char forwardmove = 0;
		char rightmove = 0;
		int buttons = 0;
	};

	class Demo
	{
	public:
		std::string ID;
		Scope<::CoD4::DM1::DemoReader> Reader;
		std::vector<DemoFrame> Frames{};
		std::array<std::string, DEMO_MAX_CONFIGSTRINGS> ConfigStrings{};
		std::vector<std::string> Weapons{};

		std::string MapName;
		std::string PlayerName;

		int Version = 0;
		int RunStart = -1;
		int LastValidFrame = 0;
		bool HasReadInformations = false;
		std::atomic<bool> IsLoaded = false;

		Demo(const std::string& id, const std::string& path);
		~Demo();

		void Open(const Ref<AsyncTask>& task);
		void ReadDemoInformations();
		void Interpolate(DemoFrame& interpolateFrame);
		void GetVersion();
		void FindRunStart(const ::CoD4::DM1::playerState_t& ps, int time);
		int RunOffset() const;
		int GetVelocity(const playerState_tt& ps);
		std::vector<std::string> ProcessChat();
		bool CanParseSnapshot();
	};
}
