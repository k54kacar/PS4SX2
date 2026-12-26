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
		// (AI-assisted) Seconds since the last read from the drive itself (not from the cache).
		double IdleSeconds() const;
		// (AI-assisted) Reads one sector near the last one, and gives it to nobody, so that the drive does not slow
		// down while the game needs nothing from the disc. Returns the time it took in ms, or -1 on failure.
		double KeepAwake();
		bool CheckMedia();
		// (AI-assisted) Disc -> ISO copy (DiscCopyPS4.cpp): reads count (<= CopyChunk()) sectors straight from
		// the drive, past the play cache, and retries each unreadable sector up to three times. On failure
		// *bad_sector is the first sector that could not be read and error says why, in words for the menu.
		bool ReadForCopy(uint32_t sector, uint32_t count, uint8_t* buffer, uint32_t* bad_sector, std::string& error);
		uint32_t CopyChunk() const;
		// (AI-assisted) INQUIRY vendor | product | revision, for the log.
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
