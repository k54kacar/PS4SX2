// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Save state slots of the running game, shared by the L3+R3 menu (main.cpp) and the
// Game settings page (SettingsPS4.cpp). The files are PCSX2's own slot files in /data/PS4SX2/sstates:
// "<serial> (<crc>).NN.p2s", plus "<...>.p2s.backup" for the state the last save replaced.
// CPU thread, with a game identified.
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
	inline constexpr unsigned SlotCount = 5; // slots 1..5, as in the L3+R3 menu

	inline std::string SlotPath(unsigned slot)
	{
		return VMManager::GetSaveStateFileName(VMManager::GetDiscSerial().c_str(), VMManager::GetDiscCRC(),
			static_cast<s32>(slot));
	}

	inline bool SlotUsed(unsigned slot, struct stat* info = nullptr)
	{
		const std::string path = SlotPath(slot);
		struct stat st = {};
		const bool used = !path.empty() && stat(path.c_str(), &st) == 0 && st.st_size > 0;
		if (info)
			*info = st;
		return used;
	}

	// "saved 5 min ago (48 MB)" or "empty". Relative age: the console's local time zone is not reliable here.
	inline std::string SlotAge(unsigned slot)
	{
		struct stat st = {};
		if (!SlotUsed(slot, &st))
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

	inline std::string DescribeSlot(unsigned slot)
	{
		return SlotUsed(slot) ? fmt::format("Slot {} {}.", slot, SlotAge(slot)) : fmt::format("Slot {} is empty.", slot);
	}

	// Deletes the slot file and its backup. False with a message when the slot is empty or a file stays.
	inline bool DeleteSlot(unsigned slot, std::string* message)
	{
		const std::string path = SlotPath(slot);
		if (path.empty() || !SlotUsed(slot))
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
} // namespace PS4SaveStates
