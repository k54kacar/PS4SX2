// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Read-only PS4 DVD transport. CD/raw audio media are not supported.
#pragma once
#include <cstdint>
#include <memory>
#include <string>

namespace PS4Disc
{
	inline constexpr const char* DevicePath = "/dev/cd0";
	struct Info
	{
		std::string serial;
		uint32_t sectors = 0;
		uint32_t layer1_start = 0;
		int dual_type = 0;
	};

	class Reader
	{
	public:
		~Reader();
		static std::unique_ptr<Reader> Open(std::string& error);
		const Info& GetInfo() const;
		// single: read only this sector on a cache miss (boot preflight), not a whole chunk.
		bool ReadSector(uint32_t sector, uint8_t* buffer, bool single = false);
		// Copies a sector only if it is already in the read cache. Never touches the drive and
		// never waits: returns false while another thread is reading. want_prefetch is set when
		// the chunk after this sector is not cached yet.
		bool TryReadCached(uint32_t sector, uint8_t* buffer, bool* want_prefetch);
		// Reads the chunk that follows the cached chunk holding this sector, if it is not cached.
		// A failed prefetch never marks the disc as failed; the game's own read reports errors.
		void PrefetchAfter(uint32_t sector);
		bool CheckMedia();
		// (AI-assisted) Disc -> ISO copy (DiscCopyPS4.cpp): reads count (<= CopyChunk()) sectors straight from
		// the drive, past the play cache, and retries each unreadable sector up to three times. On failure
		// *bad_sector is the first sector that could not be read and error says why, in words for the menu.
		bool ReadForCopy(uint32_t sector, uint32_t count, uint8_t* buffer, uint32_t* bad_sector, std::string& error);
		uint32_t CopyChunk() const;
		// (AI-assisted) Drive speed, with Sony's own read-speed command (CDB DB <rotation> <speed hi> <speed lo>, as
		// SceShellCore's _AutoMounter::OpticalDisc::setSpeed sends it; found by PS5SX2). Only values from Sony's table:
		// 1/0x80 = 8.0x, 0/0x32 = 3.2x, 0/0x20 = 2.0x (the drive's default for PS2 discs). Only sent to a Sony
		// "PS-SYSTEM" drive. The reader puts 2.0x back when it closes. Needs proper testing on the PS4 drive.
		bool SetSpeed(uint8_t rotation, uint16_t speed);
		// Tries 8.0x, then 3.2x; true when one was accepted (no timing: for play).
		bool UseFasterSpeed();
		// MB/s over `mib` MiB from `first` (after a 2 MiB warm-up); 0 on a read error.
		double TimeReads(uint32_t first, uint32_t mib);
		const std::string& DriveName() const;

	private:
		friend bool Eject(std::string& error);
		Reader();
		struct Impl;
		std::unique_ptr<Impl> m_impl;
	};

	// CPU thread only: transfer the menu's freshly probed handle into CDVD open.
	void Prepare(std::unique_ptr<Reader> reader);
	// (AI-assisted) Asks the drive to eject the disc (SCSI ALLOW MEDIUM REMOVAL, then START STOP UNIT with
	// the eject bit). No Reader may be open. Whether the PS4 lets an app do this needs testing on the console.
	bool Eject(std::string& error);
} // namespace PS4Disc
