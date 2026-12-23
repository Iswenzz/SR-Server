#include "Game.hpp"

#include "Audio/MP3.hpp"
#include "Audio/Voice.hpp"
#include "Audio/WAV.hpp"

IZ_C
{
	int G_ModelIndex(const char *name);
}

#define CS_EFFECT_NAMES 0x63E
#define CS_EFFECT_NAMES_MAX 0x64

namespace SR
{
	void GameCommands::Register()
	{
		Scr_AddFunction("legacyweapon", LegacyWeapon, qfalse);
		Scr_AddFunction("isprecached", IsPrecached, qfalse);
		Scr_AddFunction("radioplay", RadioPlay, qfalse);
		Scr_AddFunction("registerfx", RegisterFx, qfalse);
		Scr_AddFunction("registermodel", RegisterModel, qfalse);
		Scr_AddFunction("soundalias", SoundAlias, qfalse);
	}

	void GameCommands::IsPrecached()
	{
		CHECK_PARAMS(2, "Usage: IsPrecached(<name>, <type>)");

		const char *name = Scr_GetString(0);
		std::string type = Scr_GetString(1);

		if (type == "item")
			Scr_AddInt(G_FindItem(name, 0));
		else if (type == "material")
			Scr_AddInt(G_FindMaterial(name) >= 0);
		else
			Scr_AddInt(-1);
	}

	void GameCommands::LegacyWeapon()
	{
		CHECK_PARAMS(1, "Usage: LegacyWeapon(<name>)");

		static const std::map<std::string, std::string> legacyWeapons = { { "brecci_mp", "winchester1200_grip_mp" },
			{ "remington700_silencer_mp", "winchester1200_reflex_mp" }, { "mg42_mp", "mp5_reflex_mp" },
			{ "chainsaw_mp", "mp5_acog_mp" }, { "beretta_tactical_mp", "mp5_silencer_mp" },
			{ "olympia_mp", "saw_acog_mp" }, { "shovel_mp", "saw_mp" }, { "wavegun_mp", "m60e4_grip_mp" },
			{ "fn_rpg_mp", "m60e4_acog_mp" }, { "bt_rpg_mp", "m60e4_reflex_mp" }, { "pps42_mp", "saw_reflex_mp" },
			{ "shop_mp", "cobra_FFAR_mp" }, { "vip_mp", "cobra_20mm_mp" }, { "rtd_mp", "hind_FFAR_mp" },
			{ "owner_mp", "airstrike_mp" }, { "shepherd_mp", "artillery_mp" } };
		const char *name = Scr_GetString(0);
		auto newName = legacyWeapons.find(name);

		Scr_AddString(newName != std::end(legacyWeapons) ? newName->second.c_str() : name);
	}

	void GameCommands::RadioPlay()
	{
		CHECK_PARAMS(2, "Usage: RadioPlay(<name>, <type>)");

		std::string name = Scr_GetString(0);
		std::string type = Scr_GetString(1);

		if (name == "stop")
		{
			Voice::Radio = nullptr;
			return;
		}
		if (type != "mp3" && type != "wav")
		{
			Scr_ObjectError("Radio type is wav or mp3.\n");
			return;
		}
		if (!std::filesystem::exists(name))
		{
			Scr_ObjectError(std::format("Radio file name {} doesn't exists.\n", name).c_str());
			return;
		}
		Ref<Streamable> file;

		auto streamable = Voice::Audios.find(name);
		if (streamable == std::end(Voice::Audios))
		{
			if (type == "wav")
				file = CreateRef<WAV>(name);
			else if (type == "mp3")
				file = CreateRef<MP3>(name);
			Voice::Audios.insert({ name, file });
		}
		else
			file = streamable->second;

		file->Rewind();
		Voice::Radio = file;

		Log::WriteLine("^5[Radio] Playing {}", name.c_str());
	}

	// Like loadFx, but also while the map runs and undefined when the map left no slot for it.
	void GameCommands::RegisterFx()
	{
		CHECK_PARAMS(1, "Usage: RegisterFx(<name>)");

		const char *name = Scr_GetString(0);

		for (int i = 1; i < CS_EFFECT_NAMES_MAX; i++)
		{
			char effect[MAX_QPATH];
			SV_GetConfigstring(CS_EFFECT_NAMES + i, effect, sizeof(effect));

			if (!effect[0] || !Q_stricmp(effect, name))
			{
				Scr_AddInt(G_FindConfigstringIndex(name, CS_EFFECT_NAMES, CS_EFFECT_NAMES_MAX, qtrue, "effect"));
				return;
			}
		}
	}

	// Like precacheModel, but also while the map runs and false when the map left no slot for it.
	void GameCommands::RegisterModel()
	{
		CHECK_PARAMS(1, "Usage: RegisterModel(<name>)");

		const char *name = Scr_GetString(0);

		for (int i = 1; i < MAX_MODELS; i++)
		{
			char model[MAX_QPATH];
			SV_GetConfigstring(CS_MODELS + i, model, sizeof(model));

			if (!model[0] || !Q_stricmp(model, name))
			{
				const int initializing = level.initializing;
				level.initializing = 1;
				G_ModelIndex(name);
				level.initializing = initializing;

				Scr_AddBool(true);
				return;
			}
		}
		Scr_AddBool(false);
	}

	void GameCommands::SoundAlias()
	{
		const auto getSoundAlias = [](void *header, void *indata)
		{
			union XAssetHeader head;
			head.data = header;
			snd_alias_list_t *soundAlias = head.sound;

			if (!soundAlias || !soundAlias->head)
				return;

			const auto alias = soundAlias->head;
			if ((alias->flags & 0xC0) >> 6 != 2)
				return;

			const auto file = alias->soundFile;
			if (!file)
				return;

			const auto &raw = file->sound.streamSnd.filename.info.raw;
			if (!std::string_view(raw.name).ends_with(".mp3"))
				return;

			Scr_AddString(std::format("{} {}/{}", alias->aliasName, raw.dir, raw.name).c_str());
			Scr_AddArray();
		};
		Scr_MakeArray();
		DB_EnumXAssets_FastFile(ASSET_TYPE_SOUND, getSoundAlias, nullptr, true);
	}
}
