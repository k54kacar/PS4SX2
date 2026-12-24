// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Games on an SMB2/3 network share (for example a Samba share with an OPL layout),
// read with the vendored libsmb2. Settings in /data/PS4SX2/smb.ini:
//   [SMB]
//   Enabled = true
//   Server = 192.168.1.10        (IP address; host names need DNS, which this port may not have)
//   Share = PS2
//   Folder =                     (optional; its OPL folders DVD and CD are listed, else the folder itself)
//   User = name                  (empty for guest access)
//   Password = secret
//   Domain =                     (optional)
// Library entries use paths of the form smb://<server>/<share>/<folder>/<file>.iso; the CDVD layer reads
// them through the reader from CreateFileReader(). Needs proper testing on the console.
#pragma once

#include "common/Pcsx2Types.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

class ThreadedFileReader;

namespace PS4Smb
{
	inline constexpr const char* ConfigFile = "/data/PS4SX2/smb.ini";

	bool IsSmbPath(std::string_view path);

	struct Game
	{
		std::string path;  // smb://server/share/...
		std::string file;  // file name on the share
		std::string title; // display name (OPL "SLES_528.22." prefix removed)
		std::string serial; // from an OPL file name, e.g. SLES-52822; empty if unknown
		u64 size = 0;
	};

	struct ScanResult
	{
		bool enabled = false;
		std::string location; // //server/share/folder, for messages
		std::vector<Game> games;
		std::string error;
	};

	// Blocking (connects and lists the share); call it from a worker thread.
	ScanResult Scan();

	// (AI-assisted) A library entry for an smb:// path without contacting the server (file name, OPL
	// serial and title from the name). For recently played network games before the share is read.
	Game GameFromPath(const std::string& path);

	// (AI-assisted) Artwork for the menu themes: a small file from the ART folder beside DVD and CD (OPL layout).
	// Keeps one connection open between calls, for one worker thread only (MenuArtPS4.cpp).
	enum class ArtFile
	{
		Found,
		Missing,
		Unavailable, // no share configured, or it does not answer now
	};
	inline constexpr unsigned long long MaxArtFileSize = 8 * 1024 * 1024;
	ArtFile ReadArtFile(const std::string& name, std::vector<unsigned char>& data);
	void CloseArtSession();

	// For InputIsoFile: a reader for smb:// paths.
	std::unique_ptr<ThreadedFileReader> CreateFileReader();
} // namespace PS4Smb
