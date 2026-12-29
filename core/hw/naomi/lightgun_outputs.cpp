/*
 * Flycast Lightgun Edition - native Naomi lightgun outputs.
 * Initial port of DemulShooter's Ninja Assault output decoder.
 */
#include "lightgun_outputs.h"

#include "emulator.h"
#include "hw/sh4/sh4_mem.h"
#include "naomi_cart.h"
#include "naomi_roms.h"
#include "network/output.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <cstdio>
#include <string>

namespace lightgun_outputs
{
namespace
{
struct Variant
{
	const char *name;
	u32 outputOffset;
	u32 creditsOffset;
	u32 playerDataOffset;
};

constexpr Variant variants[] = {
	{ "ninjaslt",  0x0022C42D, 0x00480D0C, 0x003D9CB0 },
	{ "ninjaslta", 0x0022C4AD, 0x00480D8C, 0x003D9D30 },
	{ "ninjasltj", 0x0022C3F1, 0x00480CD4, 0x003D9C78 },
	{ "ninjasltu", 0x0022C4AD, 0x00480D8C, 0x003D9D30 },
};

struct PlayerState
{
	u32 ammo = 0;
	u32 life = 0;
	u32 clip = 0;
	u32 damaged = 0;
	u32 startLamp = 0;
	u32 gunRecoil = 0;
	u32 customRecoil = 0;
	int customRecoilFrames = 0;
};

PlayerState players[2];
u32 credits = 0;
u8 lastDamage[2] {};
bool firstUpdate = true;
// Naomi VBlank is approximately 60 Hz: wait 600 frames (~10 seconds) before reading Lupin's outputs.
constexpr u32 LUPIN_STARTUP_DELAY_FRAMES = 600;
u32 lupinStartupFrames = 0;

std::string normalizedGameId()
{
	std::string id;
	if (CurrentCartridge != nullptr && CurrentCartridge->game != nullptr && CurrentCartridge->game->name != nullptr)
		id = CurrentCartridge->game->name;
	else
		id = settings.content.gameId;
	std::transform(id.begin(), id.end(), id.begin(),
			[](unsigned char c) { return (char)std::tolower(c); });
	return id;
}

const Variant *findVariant()
{
	const std::string id = normalizedGameId();
	for (const Variant& variant : variants)
		if (id == variant.name)
			return &variant;
	return nullptr;
}

u8 *ramAt(u32 offset, u32 size)
{
	// Naomi SH-4 area-3 RAM is mirrored at 0x0C000000.
	return GetMemPtr(0x0C000000 | offset, size);
}

u8 read8(u32 offset)
{
	u8 *p = ramAt(offset, 1);
	return p != nullptr ? *p : 0;
}

u16 read16(u32 offset)
{
	u16 value = 0;
	u8 *p = ramAt(offset, sizeof(value));
	if (p != nullptr)
		std::memcpy(&value, p, sizeof(value));
	return value;
}

float readFloat(u32 offset)
{
	float value = 0.0f;
	u8 *p = ramAt(offset, sizeof(value));
	if (p != nullptr)
		std::memcpy(&value, p, sizeof(value));
	return value;
}

u32 read32(u32 offset)
{
	u32 value = 0;
	u8 *p = ramAt(offset, sizeof(value));
	if (p != nullptr)
		std::memcpy(&value, p, sizeof(value));
	return value;
}

void emit(const char *name, u32 value)
{
	networkOutput.output(name, value);
}

void emitPlayer(int player, const PlayerState& state)
{
	const char *prefix = player == 0 ? "P1_" : "P2_";
	char name[32];
	auto send = [&](const char *suffix, u32 value) {
		std::snprintf(name, sizeof(name), "%s%s", prefix, suffix);
		emit(name, value);
	};
	send("Ammo", state.ammo);
	send("Clip", state.clip);
	send("Life", state.life);
	send("Damaged", state.damaged);
	send("LmpStart", state.startLamp);
	send("GunRecoil", state.gunRecoil);
	send("CtmRecoil", state.customRecoil);
}

void emitMokPlayer(int player, const PlayerState& state)
{
	const char *prefix = player == 0 ? "P1_" : "P2_";
	char name[32];
	auto send = [&](const char *suffix, u32 value) {
		std::snprintf(name, sizeof(name), "%s%s", prefix, suffix);
		emit(name, value);
	};
	send("Ammo", state.ammo);
	send("Clip", state.clip);
	send("Life", state.life);
	send("Damaged", state.damaged);
	send("LmpStart", state.startLamp);
	send("CtmRecoil", state.customRecoil);
}

void updateMok()
{
	// MOK stores a pointer to the player-1 structure in Naomi RAM.
	// DemulShooter masks this pointer to the 25-bit Naomi RAM window.
	const u32 player1Offset = read32(0x00023464) & 0x01FFFFFF;
	const u32 player2Offset = player1Offset + 0x64;
	PlayerState next[2] {};
	const u8 status[2] = {
		read8(player1Offset + 0x48),
		read8(player2Offset + 0x48)
	};

	for (int p = 0; p < 2; ++p)
	{
		const u32 data = p == 0 ? player1Offset : player2Offset;
		if (status[p] == 7 || status[p] == 8)
		{
			next[p].life = read8(data + 0x5C);
			next[p].ammo = read8(data + 0x58);
			next[p].clip = next[p].ammo > 0 ? 1 : 0;
			next[p].damaged = next[p].life < players[p].life && players[p].life != 0 ? 1 : 0;
			if (next[p].ammo < players[p].ammo)
				next[p].customRecoilFrames = 3;
		}
		if (next[p].customRecoilFrames == 0 && players[p].customRecoilFrames > 0)
			next[p].customRecoilFrames = players[p].customRecoilFrames - 1;
		next[p].customRecoil = next[p].customRecoilFrames > 0 ? 1 : 0;
		next[p].customRecoilFrames = std::max(0, next[p].customRecoilFrames);
	}

	const u8 startBits = read8(0x000EC396);
	next[0].startLamp = (startBits >> 7) & 1;
	next[1].startLamp = (startBits >> 4) & 1;
	const u32 nextCredits = read8(player1Offset + 0x7C);

	if (firstUpdate || nextCredits != credits)
		emit("Credits", nextCredits);
	for (int p = 0; p < 2; ++p)
	{
		const PlayerState& old = players[p];
		const PlayerState& cur = next[p];
		if (firstUpdate || old.ammo != cur.ammo || old.life != cur.life
				|| old.clip != cur.clip || old.damaged != cur.damaged
				|| old.startLamp != cur.startLamp || old.customRecoil != cur.customRecoil)
			emitMokPlayer(p, cur);
	}
	players[0] = next[0];
	players[1] = next[1];
	credits = nextCredits;
	firstUpdate = false;
}


void emitHotd2Player(int player, const PlayerState& state)
{
	const char *prefix = player == 0 ? "P1_" : "P2_";
	char name[32];
	auto send = [&](const char *suffix, u32 value) {
		std::snprintf(name, sizeof(name), "%s%s", prefix, suffix);
		emit(name, value);
	};
	send("Ammo", state.ammo);
	send("Clip", state.clip);
	send("Life", state.life);
	send("Damaged", state.damaged);
	send("LmpStart", state.startLamp);
	send("CtmRecoil", state.customRecoil);
}

void updateHotd2(u32 dataPointerOffset)
{
	// HOTD2 keeps a pointer to the player data structure in Naomi RAM.
	const u32 player1Offset = (read32(dataPointerOffset) & 0x01FFFFFF) + 0x04;
	const u32 player2Offset = player1Offset + 0x100;
	const u32 playerOffsets[2] = { player1Offset, player2Offset };
	PlayerState next[2] {};

	for (int p = 0; p < 2; ++p)
	{
		const u32 data = playerOffsets[p];
		if (read8(data) == 5) // In game
		{
			next[p].life = read8(data + 0x0C);
			next[p].ammo = read8(data + 0x20);
			next[p].clip = next[p].ammo > 0 ? 1 : 0;
			next[p].damaged = next[p].life < players[p].life && players[p].life > 0 ? 1 : 0;
			if (next[p].ammo < players[p].ammo)
				next[p].customRecoilFrames = 3;
		}

		if (next[p].customRecoilFrames == 0 && players[p].customRecoilFrames > 0)
			next[p].customRecoilFrames = players[p].customRecoilFrames - 1;
		next[p].customRecoil = next[p].customRecoilFrames > 0 ? 1 : 0;
		next[p].customRecoilFrames = std::max(0, next[p].customRecoilFrames);
		next[p].startLamp = (read8(data + 0xFB) >> 6) & 1;
	}

	const u32 nextCredits = read8(player1Offset + 0x75C);
	if (firstUpdate || nextCredits != credits)
		emit("Credits", nextCredits);

	for (int p = 0; p < 2; ++p)
	{
		const PlayerState& old = players[p];
		const PlayerState& cur = next[p];
		if (firstUpdate || old.ammo != cur.ammo || old.life != cur.life
				|| old.clip != cur.clip || old.damaged != cur.damaged
				|| old.startLamp != cur.startLamp || old.customRecoil != cur.customRecoil)
			emitHotd2Player(p, cur);
	}

	players[0] = next[0];
	players[1] = next[1];
	credits = nextCredits;
	firstUpdate = false;
}


void emitStandardPlayer(int player, const PlayerState& state)
{
	emitPlayer(player, state);
}

void updateConfmiss()
{
	const u32 player1 = read32(0x0002FBAC) & 0x01FFFFFF;
	const u32 player2 = player1 + 0x40;
	const u32 ammoBase = read32(0x0002AA50) & 0x01FFFFFF;
	const u32 p1Ammo = ammoBase - 0x14;
	const u32 p2Ammo = ammoBase + 0x100;
	const u32 creditsOffset = read32(0x0002F88C) & 0x01FFFFFF;
	const u32 statuses[2] = { read8(player1), read8(player2) };
	const u32 playerOffsets[2] = { player1, player2 };
	const u32 ammoOffsets[2] = { p1Ammo, p2Ammo };
	PlayerState next[2] {};
	for (int p = 0; p < 2; ++p)
	{
		if (statuses[p] == 0 || statuses[p] == 1)
		{
			next[p].life = read8(playerOffsets[p] + 0x14);
			next[p].ammo = read8(ammoOffsets[p]);
			next[p].clip = next[p].ammo > 0 ? 1 : 0;
			next[p].damaged = next[p].life < players[p].life && players[p].life > 0 ? 1 : 0;
			if (next[p].ammo < players[p].ammo)
				next[p].customRecoilFrames = 3;
		}
		if (next[p].customRecoilFrames == 0 && players[p].customRecoilFrames > 0)
			next[p].customRecoilFrames = players[p].customRecoilFrames - 1;
		next[p].customRecoil = next[p].customRecoilFrames > 0 ? 1 : 0;
		next[p].customRecoilFrames = std::max(0, next[p].customRecoilFrames);
	}
	const u8 startBits = read8(0x00152AEA);
	next[0].startLamp = (startBits >> 7) & 1;
	next[1].startLamp = (startBits >> 4) & 1;
	const u32 nextCredits = read8(creditsOffset);
	if (firstUpdate || nextCredits != credits)
		emit("Credits", nextCredits);
	for (int p = 0; p < 2; ++p)
	{
		const PlayerState& old = players[p];
		const PlayerState& cur = next[p];
		if (firstUpdate || old.ammo != cur.ammo || old.life != cur.life
				|| old.clip != cur.clip || old.damaged != cur.damaged
				|| old.startLamp != cur.startLamp || old.customRecoil != cur.customRecoil)
			emitStandardPlayer(p, cur);
	}
	players[0] = next[0];
	players[1] = next[1];
	credits = nextCredits;
	firstUpdate = false;
}

void updateDeathCrimson(bool original)
{
	const u32 inGameOffset = original ? 0x000982B8 : 0x00096680;
	const u32 p1AmmoOffset = original ? 0x0018E395 : 0x0018BFC9;
	const u32 creditsOffset = original ? 0x0009917C : 0x000974A8;
	const u32 p2AmmoOffset = p1AmmoOffset + 0x3C;
	const bool gameplay = read8(inGameOffset) == 1;
	const u32 ammoOffsets[2] = { p1AmmoOffset, p2AmmoOffset };
	const u32 creditsLifeOffsets[2] = { creditsOffset + 0x04, creditsOffset + 0x08 };
	PlayerState next[2] {};
	for (int p = 0; p < 2; ++p)
	{
		if (read8(ammoOffsets[p] + 0x0C) == 1 && gameplay)
		{
			next[p].life = (u32)std::max(0.0f, readFloat(creditsLifeOffsets[p]) * 100.0f);
			next[p].ammo = read8(ammoOffsets[p]);
			next[p].clip = next[p].ammo > 0 ? 1 : 0;
			next[p].damaged = next[p].life < players[p].life && players[p].life > 0 ? 1 : 0;
			if (next[p].ammo < players[p].ammo)
				next[p].customRecoilFrames = 3;
		}
		if (next[p].customRecoilFrames == 0 && players[p].customRecoilFrames > 0)
			next[p].customRecoilFrames = players[p].customRecoilFrames - 1;
		next[p].customRecoil = next[p].customRecoilFrames > 0 ? 1 : 0;
		next[p].customRecoilFrames = std::max(0, next[p].customRecoilFrames);
	}
	if (original)
	{
		next[0].startLamp = read8(0x00098258);
		next[1].startLamp = read8(0x0009825C);
	}
	else
	{
		const u8 startBits = read8(0x001C8D16);
		next[0].startLamp = (startBits >> 7) & 1;
		next[1].startLamp = (startBits >> 4) & 1;
	}
	const u32 nextCredits = read8(creditsOffset);
	if (firstUpdate || nextCredits != credits)
		emit("Credits", nextCredits);
	for (int p = 0; p < 2; ++p)
	{
		const PlayerState& old = players[p];
		const PlayerState& cur = next[p];
		if (firstUpdate || old.ammo != cur.ammo || old.life != cur.life
				|| old.clip != cur.clip || old.damaged != cur.damaged
				|| old.startLamp != cur.startLamp || old.customRecoil != cur.customRecoil)
			emitStandardPlayer(p, cur);
	}
	players[0] = next[0];
	players[1] = next[1];
	credits = nextCredits;
	firstUpdate = false;
}

void updateLupinSho()
{
	if (lupinStartupFrames < LUPIN_STARTUP_DELAY_FRAMES)
	{
		++lupinStartupFrames;
		if (lupinStartupFrames < LUPIN_STARTUP_DELAY_FRAMES)
			return;
	}

	PlayerState next[2] {};
	if (readFloat(0x00A4C780) == 1.0f)
	{
		const float active[2] = { readFloat(0x00A4C760), readFloat(0x00A4C764) };
		const u32 lifeOffsets[2] = { 0x00A4C8B0, 0x00A4C8B4 };
		const u32 ammoOffsets[2] = { 0x00A4C830, 0x00A4C834 };
		for (int p = 0; p < 2; ++p)
		{
			if (active[p] == 1.0f)
			{
				next[p].life = (u32)std::max(0.0f, readFloat(lifeOffsets[p]));
				next[p].ammo = (u32)std::max(0.0f, readFloat(ammoOffsets[p]));
				next[p].clip = next[p].ammo > 0 ? 1 : 0;
				next[p].damaged = next[p].life < players[p].life && players[p].life > 0 ? 1 : 0;
				if (next[p].ammo < players[p].ammo)
					next[p].customRecoilFrames = 3;
			}
		}
	}
	for (int p = 0; p < 2; ++p)
	{
		if (next[p].customRecoilFrames == 0 && players[p].customRecoilFrames > 0)
			next[p].customRecoilFrames = players[p].customRecoilFrames - 1;
		next[p].customRecoil = next[p].customRecoilFrames > 0 ? 1 : 0;
		next[p].customRecoilFrames = std::max(0, next[p].customRecoilFrames);
	}
	const u8 startBits = read8(0x00B77C16);
	next[0].startLamp = (startBits >> 7) & 1;
	next[1].startLamp = (startBits >> 4) & 1;
	const u32 nextCredits = read8(0x00B69FF8);
	if (firstUpdate || nextCredits != credits)
		emit("Credits", nextCredits);
	for (int p = 0; p < 2; ++p)
	{
		const PlayerState& old = players[p];
		const PlayerState& cur = next[p];
		if (firstUpdate || old.ammo != cur.ammo || old.life != cur.life
				|| old.clip != cur.clip || old.damaged != cur.damaged
				|| old.startLamp != cur.startLamp || old.customRecoil != cur.customRecoil)
			emitStandardPlayer(p, cur);
	}
	players[0] = next[0];
	players[1] = next[1];
	credits = nextCredits;
	firstUpdate = false;
}


}

void reset()
{
	EventManager::unlisten(Event::VBlank, update, nullptr);
	players[0] = {};
	players[1] = {};
	credits = 0;
	lastDamage[0] = lastDamage[1] = 0;
	firstUpdate = true;
	lupinStartupFrames = 0;
	if (settings.platform.isNaomi())
		EventManager::listen(Event::VBlank, update, nullptr);
}

void term()
{
	EventManager::unlisten(Event::VBlank, update, nullptr);
	players[0] = {};
	players[1] = {};
	lastDamage[0] = lastDamage[1] = 0;
	firstUpdate = true;
	lupinStartupFrames = 0;
}

void update(Event, void *)
{
	if (!settings.platform.isNaomi())
		return;
	const std::string gameId = normalizedGameId();
	if (gameId == "mok")
	{
		updateMok();
		return;
	}
	if (gameId == "hotd2")
	{
		updateHotd2(0x00096FA0);
		return;
	}
	if (gameId == "hotd2o")
	{
		updateHotd2(0x00096F58);
		return;
	}
	if (gameId == "hotd2p")
	{
		updateHotd2(0x00082D00);
		return;
	}
	if (gameId == "confmiss")
	{
		updateConfmiss();
		return;
	}
	if (gameId == "deathcox")
	{
		updateDeathCrimson(true);
		return;
	}
	if (gameId == "deathcoxo")
	{
		updateDeathCrimson(false);
		return;
	}
	if (gameId == "lupinsho")
	{
		updateLupinSho();
		return;
	}
	const Variant *variant = findVariant();
	if (variant == nullptr)
		return;

	PlayerState next[2] {};
	const u32 playerData = variant->playerDataOffset;
	const bool gameplay = read8(playerData + 0x1A) == 1;
	if (gameplay)
	{
		for (int p = 0; p < 2; ++p)
		{
			next[p].life = read16(playerData + 0x54 + (u32)p * 2);
			const u8 damage = read8(playerData + 0xBC + (u32)p * 2);
			next[p].damaged = damage != 0 && lastDamage[p] == 0 ? 1 : 0;
			lastDamage[p] = damage;
			if (next[p].life > 0)
			{
				next[p].ammo = read16(playerData + 0x62 + (u32)p * 2);
				next[p].clip = next[p].ammo > 0 ? 1 : 0;
				if (next[p].ammo < players[p].ammo)
					next[p].customRecoilFrames = 3;
			}
		}
	}

	const u8 outputBits = read8(variant->outputOffset);
	next[0].startLamp = (outputBits >> 6) & 1;
	next[1].startLamp = (outputBits >> 4) & 1;
	next[0].gunRecoil = (outputBits >> 7) & 1;
	next[1].gunRecoil = (outputBits >> 5) & 1;

	for (int p = 0; p < 2; ++p)
	{
		if (next[p].customRecoilFrames == 0 && players[p].customRecoilFrames > 0)
			next[p].customRecoilFrames = players[p].customRecoilFrames - 1;
		next[p].customRecoil = next[p].customRecoilFrames > 0 ? 1 : 0;
		next[p].customRecoilFrames = std::max(0, next[p].customRecoilFrames);
	}

	const u32 nextCredits = read8(variant->creditsOffset);
	if (firstUpdate || nextCredits != credits)
		emit("Credits", nextCredits);
	for (int p = 0; p < 2; ++p)
	{
		const PlayerState& old = players[p];
		const PlayerState& cur = next[p];
		if (firstUpdate || old.ammo != cur.ammo || old.life != cur.life
				|| old.clip != cur.clip || old.damaged != cur.damaged
				|| old.startLamp != cur.startLamp || old.gunRecoil != cur.gunRecoil
				|| old.customRecoil != cur.customRecoil)
			emitPlayer(p, cur);
	}
	players[0] = next[0];
	players[1] = next[1];
	credits = nextCredits;
	firstUpdate = false;
}
}
