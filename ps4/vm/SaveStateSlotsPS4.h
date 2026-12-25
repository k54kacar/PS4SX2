// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Save state slots of a game, shared by the emulator menu (main.cpp) and the Game
// settings page (SettingsPS4.cpp, also opened from the library for a game that is not running).
// The files are PCSX2's own slot files in /data/PS4SX2/sstates: "<serial> (<crc>).NN.p2s", plus
// "<...>.p2s.backup" for the state the last save replaced and "<...>.p2s.bmp" for the slot's picture. CPU thread.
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

	// "5 min ago". Relative, so the console's time zone does not matter.
	inline std::string TimeAgo(long long when)
	{
		const long long age = std::max<long long>(0, static_cast<long long>(time(nullptr)) - when);
		if (age < 60)
			return "just now";
		if (age < 3600)
			return fmt::format("{} min ago", age / 60);
		if (age < 48 * 3600)
			return fmt::format("{} h ago", age / 3600);
		return fmt::format("{} days ago", age / 86400);
	}

	// "5 min ago", or an empty text for an empty slot.
	inline std::string SlotWhen(const Game& game, unsigned slot)
	{
		struct stat st = {};
		return SlotUsed(game, slot, &st) ? TimeAgo(static_cast<long long>(st.st_mtime)) : std::string();
	}

	// "saved 5 min ago (48 MB)" or "empty".
	inline std::string SlotAge(const Game& game, unsigned slot)
	{
		struct stat st = {};
		if (!SlotUsed(game, slot, &st))
			return "empty";
		return fmt::format("saved {} ({} MB)", TimeAgo(static_cast<long long>(st.st_mtime)),
			(static_cast<long long>(st.st_size) + (1 << 19)) >> 20);
	}

	inline std::string DescribeSlot(const Game& game, unsigned slot)
	{
		return SlotUsed(game, slot) ? fmt::format("Slot {} {}.", slot, SlotAge(game, slot)) :
		                              fmt::format("Slot {} is empty.", slot);
	}

	// The game picture that was saved with the slot, as the menus ask for it: "<file>?<time>", so a new picture is not
	// mistaken for the old one. Empty when there is none, or when the state has been replaced without a new picture.
	inline std::string PictureFile(const std::string& state_path) { return state_path.empty() ? std::string() : state_path + ".bmp"; }
	inline std::string SlotPicture(const Game& game, unsigned slot)
	{
		struct stat state = {}, picture = {};
		if (!SlotUsed(game, slot, &state))
			return {};
		const std::string file = PictureFile(SlotPath(game, slot));
		if (stat(file.c_str(), &picture) != 0 || picture.st_size <= 0 || picture.st_mtime < state.st_mtime)
			return {};
		return fmt::format("{}?{}", file, static_cast<long long>(picture.st_mtime));
	}

	// Deletes the slot file, its picture and its backup. False with a message when the slot is empty or a file stays.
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
		if (removed)
			unlink(PictureFile(path).c_str()); // the same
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
