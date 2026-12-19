// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Save state slots of a game, shared by the emulator menu (main.cpp) and the Game
// settings page (SettingsPS4.cpp, also opened from the library for a game that is not running).
// The files are PCSX2's own slot files in /data/PS4SX2/sstates: "<serial> (<crc>).NN.p2s", plus
// "<...>.p2s.backup" for the state the last save replaced. CPU thread.
#pragma once

#include "VMManager.h"
#include "fmt/format.h"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <ctime>
#include <string>

namespace PS4SaveStates
{
	inline constexpr unsigned SlotCount = 5; // slots 1..5, as in the emulator menu

	struct Game
	{
		std::string serial;
		u32 crc = 0;
	};

	// The game in the VM.
	inline Game RunningGame()
	{
		return {VMManager::GetDiscSerial(), VMManager::GetDiscCRC()};
	}

	inline std::string SlotPath(const Game& game, unsigned slot)
	{
		if (game.serial.empty() && game.crc == 0)
			return {};
		return VMManager::GetSaveStateFileName(game.serial.c_str(), game.crc, static_cast<s32>(slot));
	}

	inline bool SlotUsed(const Game& game, unsigned slot, struct stat* info = nullptr)
	{
		const std::string path = SlotPath(game, slot);
		struct stat st = {};
		const bool used = !path.empty() && stat(path.c_str(), &st) == 0 && st.st_size > 0;
		if (info)
			*info = st;
		return used;
	}

	// "saved 5 min ago (48 MB)" or "empty". Relative age: the console's local time zone is not reliable here.
	inline std::string SlotAge(const Game& game, unsigned slot)
	{
		struct stat st = {};
		if (!SlotUsed(game, slot, &st))
			return "empty";
		const long long age = std::max<long long>(0, static_cast<long long>(time(nullptr)) - static_cast<long long>(st.st_mtime));
		std::string when;
		if (age < 60)
			when = "just now";
		else if (age < 3600)
			when = fmt::format("{} min ago", age / 60);
		else if (age < 48 * 3600)
			when = fmt::format("{} h ago", age / 3600);
		else
			when = fmt::format("{} days ago", age / 86400);
		return fmt::format("saved {} ({} MB)", when, (static_cast<long long>(st.st_size) + (1 << 19)) >> 20);
	}

	inline std::string DescribeSlot(const Game& game, unsigned slot)
	{
		return SlotUsed(game, slot) ? fmt::format("Slot {} {}.", slot, SlotAge(game, slot)) :
		                              fmt::format("Slot {} is empty.", slot);
	}

	// Deletes the slot file and its backup. False with a message when the slot is empty or a file stays.
	inline bool DeleteSlot(const Game& game, unsigned slot, std::string* message)
	{
		const std::string path = SlotPath(game, slot);
		if (path.empty() || !SlotUsed(game, slot))
		{
			if (message)
				*message = fmt::format("Slot {} is already empty.", slot);
			return false;
		}
		const bool removed = unlink(path.c_str()) == 0;
		const int error = removed ? 0 : errno;
		const std::string backup = path + ".backup";
		unlink(backup.c_str()); // may not exist
		if (message)
			*message = removed ? fmt::format("Slot {} deleted.", slot) :
			                     fmt::format("Could not delete slot {} ({}).", slot, std::strerror(error));
		return removed;
	}

	// The running game (emulator menu).
	inline std::string SlotPath(unsigned slot) { return SlotPath(RunningGame(), slot); }
	inline bool SlotUsed(unsigned slot, struct stat* info = nullptr) { return SlotUsed(RunningGame(), slot, info); }
	inline std::string SlotAge(unsigned slot) { return SlotAge(RunningGame(), slot); }
	inline std::string DescribeSlot(unsigned slot) { return DescribeSlot(RunningGame(), slot); }
	inline bool DeleteSlot(unsigned slot, std::string* message) { return DeleteSlot(RunningGame(), slot, message); }
} // namespace PS4SaveStates
