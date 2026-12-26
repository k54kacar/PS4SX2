// SPDX-License-Identifier: GPL-3.0+
#include "common/Error.h"
#include "PhysicalDisc.h"
#include "CDVD/CDVDcommon.h"
#include "Counters.h"
#include "ps4/core/ThreadAffinityPS4.h"
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <pthread.h>
#include <unistd.h>

extern void ProbeLog(const char* format, ...);

namespace
{
	// (AI-assisted) PS4-only CDVD adapter. A failed read never publishes its buffer.
	std::unique_ptr<PS4Disc::Reader> s_prepared, s_reader;
	std::mutex s_lock;
	std::condition_variable s_wake;
	std::condition_variable s_completed;
	pthread_t s_thread{};
	bool s_running = false, s_stop = false, s_request = false, s_tray_open = false;
	u32 s_sector = 0;
	u64 s_generation = 0;
	// (AI-assisted) Read-ahead: s_prefetch asks the worker to read the chunk after
	// s_prefetch_sector when no game request is waiting. Game requests always go first.
	bool s_prefetch = false, s_sequential = false, s_have_last = false;
	u32 s_prefetch_sector = 0, s_last_sector = 0;
	u64 s_served_from_cache = 0;
	s32 s_result = -1;
	std::array<u8, 2048> s_buffer{};
	using Clock = std::chrono::steady_clock;
	Clock::time_point s_requested_at{}, s_next_wait_log{};

	// (AI-assisted) Silent Hill 2 stood still for 1.2 s when it needed the disc after 15 s without a read: the PS4's
	// drive slows down when nobody uses it, a PS2 keeps the disc turning. So while the game runs, the drive gets a
	// small read after AWAKE_AFTER seconds without one; not while the game is paused, and no longer than AWAKE_LIMIT
	// after the last thing the game read. Off with /data/PS4SX2/vm-no-disc-awake. Needs proper testing on the console.
	constexpr double AWAKE_AFTER = 5.0;
	constexpr std::chrono::minutes AWAKE_LIMIT{10};
	bool s_keep_awake = false; // also off after the first such read that fails
	Clock::time_point s_used_at{};
	u32 s_awake_reads = 0;
	uint s_awake_frame = 0;

	// Reader thread, about once a second when there is nothing else to do.
	void KeepDriveAwake(const Clock::time_point used_at)
	{
		const uint frame = g_FrameCount;
		const bool running = frame != s_awake_frame;
		s_awake_frame = frame;
		if (!running || Clock::now() - used_at > AWAKE_LIMIT || s_reader->IdleSeconds() < AWAKE_AFTER)
			return;
		const double ms = s_reader->KeepAwake();
		if (ms < 0)
			s_keep_awake = false;
		if (++s_awake_reads <= 3 || s_awake_reads % 64 == 0 || ms < 0 || ms >= 250)
			ProbeLog("Physical disc: kept awake reads=%u ms=%.0f%s\n", s_awake_reads, ms, ms < 0 ? " (failed, no more of them)" : "");
	}

	void* ReadWorker(void*)
	{
		pthread_setname_np(pthread_self(), "PS4 DVD reader");
		// (AI-assisted) The reader was created by the EE thread and inherited its core (2).
		// Core 1 is not pinned by any emulator thread. Needs proper testing on the console.
		PS4ThreadAffinity::PinCurrentThread("DVD", 1);
		ProbeLog("Physical disc: asynchronous reader started\n");
		std::unique_lock<std::mutex> lock(s_lock);
		for (;;)
		{
			const auto work = [] { return s_stop || s_request || s_prefetch; };
			if (!s_keep_awake)
				s_wake.wait(lock, work);
			else if (!s_wake.wait_for(lock, std::chrono::seconds(1), work))
			{
				const auto used_at = s_used_at;
				lock.unlock();
				KeepDriveAwake(used_at);
				lock.lock();
				continue;
			}
			if (s_stop)
				break;
			if (!s_request)
			{
				const u32 after = s_prefetch_sector;
				s_prefetch = false;
				lock.unlock();
				s_reader->PrefetchAfter(after);
				lock.lock();
				continue;
			}
			const u32 sector = s_sector;
			const u64 generation = s_generation;
			const auto requested_at = s_requested_at;
			const bool sequential = s_sequential;
			s_request = false;
			lock.unlock();
			if (generation <= 8)
				ProbeLog("Physical disc: async begin request=%llu LBA=%u\n", static_cast<unsigned long long>(generation), sector);
			std::array<u8, 2048> buffer{};
			const double idle = s_reader->IdleSeconds();
			const bool success = s_reader->ReadSector(sector, buffer.data());
			const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - requested_at).count();
			if (generation <= 8 || generation % 1024 == 0 || !success || elapsed >= 250)
				ProbeLog("Physical disc: async complete request=%llu LBA=%u success=%d elapsed_ms=%lld drive_idle_s=%.1f\n",
					static_cast<unsigned long long>(generation), sector, success, static_cast<long long>(elapsed), idle);
			lock.lock();
			if (generation == s_generation)
			{
				s_result = success ? 0 : -1;
				if (success)
					s_buffer = buffer;
				s_completed.notify_all();
			}
			// A miss inside a sequential stream: read the next chunk while the game uses this one.
			if (success && sequential && !s_prefetch)
			{
				s_prefetch = true;
				s_prefetch_sector = sector;
			}
		}
		ProbeLog("Physical disc: reader stopped, sectors served from cache without a wait=%llu kept_awake_reads=%u\n",
			static_cast<unsigned long long>(s_served_from_cache), s_awake_reads);
		return nullptr;
	}

	void Close()
	{
		if (s_running)
		{
			{
				std::lock_guard<std::mutex> lock(s_lock);
				s_stop = true;
			}
			s_wake.notify_one();
			pthread_join(s_thread, nullptr);
			s_running = false;
		}
		s_reader.reset();
		s_result = -1;
		s_request = false;
		s_generation = 0;
		s_prefetch = s_sequential = s_have_last = false;
		s_prefetch_sector = s_last_sector = 0;
		s_served_from_cache = 0;
	}
	bool Open(std::string filename, Error* error)
	{
		Close();
		if (filename != PS4Disc::DevicePath || !s_prepared)
		{
			Error::SetString(error, "Open the Disc panel and refresh the physical DVD before starting it.");
			return false;
		}
		s_reader = std::move(s_prepared);
		if (!s_reader->CheckMedia())
		{
			Error::SetString(error, "DVD changed or became unavailable after selection.");
			s_reader.reset();
			return false;
		}
		// Fail opening the source if the VM cannot read the primary descriptor.
		// Otherwise PCSX2 can continue into BIOS with an empty/Unknown Game identity.
		std::array<u8, 2048> descriptor{};
		if (!s_reader->ReadSector(16, descriptor.data(), true) || descriptor[0] != 1 ||
			std::memcmp(descriptor.data() + 1, "CD001\1", 6) != 0)
		{
			Error::SetString(error, "Physical DVD boot read failed at sector 16. Check the Physical disc log.");
			ProbeLog("Physical disc: boot preflight failed; refusing to start with an unreadable DVD\n");
			s_reader.reset();
			return false;
		}
		ProbeLog("Physical disc: boot preflight OK LBA=16 (single-sector read)\n");
		s_stop = false;
		s_tray_open = false;
		s_used_at = Clock::now();
		s_awake_reads = 0;
		s_keep_awake = access("/data/PS4SX2/vm-no-disc-awake", F_OK) != 0;
		pthread_attr_t attr;
		int result = pthread_attr_init(&attr);
		if (result == 0)
		{
			result = pthread_attr_setstacksize(&attr, 256 * 1024);
			if (result == 0)
				result = pthread_create(&s_thread, &attr, ReadWorker, nullptr);
			pthread_attr_destroy(&attr);
		}
		if (result != 0)
		{
			Error::SetString(error, "Could not start the physical DVD reader thread.");
			ProbeLog("Physical disc: pthread_create failed=%d\n", result);
			s_reader.reset();
			return false;
		}
		s_running = true;
		ProbeLog("Physical disc: CDVD mounted %s, asynchronous DVD reads active, keep_awake=%s\n", s_reader->GetInfo().serial.c_str(), s_keep_awake ? "on" : "off");
		return true;
	}
	bool Precache(ProgressCallback*, Error* error)
	{
		Error::SetString(error, "Physical DVD precaching is unavailable.");
		return false;
	}
	s32 ReadTrack(u32 sector, int mode)
	{
		std::lock_guard<std::mutex> lock(s_lock);
		++s_generation;
		s_result = -1;
		s_request = false;
		if (!s_reader || s_tray_open || mode != CDVD_MODE_2048 || sector >= s_reader->GetInfo().sectors)
			return -1;
		const bool sequential = s_have_last && sector == s_last_sector + 1;
		s_last_sector = sector;
		s_have_last = true;
		s_used_at = Clock::now();
		// (AI-assisted) Cache hit: complete now, without waking the reader thread. The EE's next
		// GetBuffer sees the data at once. Busy reader or miss: queue as before.
		bool want_prefetch = false;
		if (s_reader->TryReadCached(sector, s_buffer.data(), &want_prefetch))
		{
			s_result = 0;
			++s_served_from_cache;
			if (want_prefetch && !s_prefetch)
			{
				s_prefetch = true;
				s_prefetch_sector = sector;
				s_wake.notify_one();
			}
			return 0;
		}
		s_sector = sector;
		s_sequential = sequential;
		s_result = -2;
		s_request = true;
		s_requested_at = Clock::now();
		s_next_wait_log = s_requested_at + std::chrono::seconds(1);
		if (s_generation <= 8)
			ProbeLog("Physical disc: async queued request=%llu LBA=%u\n", static_cast<unsigned long long>(s_generation), sector);
		s_wake.notify_one();
		return 0;
	}
	s32 GetBuffer(u8* buffer)
	{
		std::unique_lock<std::mutex> lock(s_lock);
		// (AI-assisted) Sleep(0) in the core's polling loop is a no-op on PS4; release the
		// CPU while optical I/O is pending. The reader now runs on its own core (see ReadWorker).
		// This scheduling change needs proper testing with physical media.
		if (s_result == -2)
			s_completed.wait_for(lock, std::chrono::milliseconds(1), [] { return s_result != -2; });
		if (s_result == -2 && Clock::now() >= s_next_wait_log)
		{
			const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - s_requested_at).count();
			ProbeLog("Physical disc: async pending request=%llu LBA=%u elapsed_ms=%lld queued=%d\n",
				static_cast<unsigned long long>(s_generation), s_sector, static_cast<long long>(elapsed), s_request);
			s_next_wait_log = Clock::now() + std::chrono::seconds(1);
		}
		if (s_result == 0)
			std::memcpy(buffer, s_buffer.data(), s_buffer.size());
		return s_result;
	}
	s32 ReadSector(u8* buffer, u32 sector, int mode)
	{
		return s_reader && !s_tray_open && mode == CDVD_MODE_2048 && s_reader->ReadSector(sector, buffer) ? 0 : -1;
	}
	s32 SubQ(u32, cdvdSubQ*) { return -1; }
	s32 GetTN(cdvdTN* tn)
	{
		if (!s_reader || s_tray_open)
			return -1;
		tn->strack = tn->etrack = 1;
		return 0;
	}
	s32 GetTD(u8 track, cdvdTD* td)
	{
		if (!s_reader || s_tray_open || track > 1)
			return -1;
		td->lsn = track ? 0 : s_reader->GetInfo().sectors;
		td->type = CDVD_MODE1_TRACK;
		return 0;
	}
	s32 GetDual(s32* type, u32* layer)
	{
		if (!s_reader || s_tray_open)
			return -1;
		*type = s_reader->GetInfo().dual_type;
		*layer = s_reader->GetInfo().layer1_start;
		return 0;
	}
	s32 GetTOC(void* output)
	{
		if (!s_reader || s_tray_open)
			return -1;
		// DVD TOC encoding matches PCSX2's CDVDdiscReader.cpp (PCSX2 Dev Team, GPL-3.0+).
		const auto& info = s_reader->GetInfo();
		auto* toc = static_cast<u8*>(output);
		std::memset(toc, 0, 2048);
		toc[0] = info.dual_type ? 0x24 : 0x04;
		toc[1] = 2;
		toc[2] = 0xf2;
		toc[4] = info.dual_type ? 0x41 : 0x86;
		toc[5] = info.dual_type ? 0x95 : 0x72;
		toc[12] = 1;
		toc[13] = 2;
		toc[14] = info.dual_type == 2 ? 0x31 : info.dual_type == 1 ? 0x21 :
		                                                             1;
		toc[15] = info.dual_type ? 0x10 : 0;
		toc[17] = 3;
		const u32 last = (info.dual_type ? info.layer1_start : info.sectors) + 0x30000 - 1;
		const unsigned offset = info.dual_type == 2 ? 24 : 20;
		for (unsigned i = 0; i < 4; ++i)
			toc[offset + i] = last >> (24 - i * 8);
		return 0;
	}
	s32 DiskType() { return s_reader && !s_tray_open ? (s_reader->GetInfo().dual_type ? CDVD_TYPE_DETCTDVDD : CDVD_TYPE_DETCTDVDS) : CDVD_TYPE_NODISC; }
	s32 TrayStatus() { return s_tray_open ? CDVD_TRAY_OPEN : CDVD_TRAY_CLOSE; }
	s32 TrayOpen()
	{
		std::lock_guard<std::mutex> lock(s_lock);
		s_tray_open = true;
		++s_generation;
		s_request = false;
		s_result = -1;
		s_completed.notify_all();
		return 0; // Virtual tray only. Never eject the PS4 drive from emulated commands.
	}
	s32 TrayClose()
	{
		s_tray_open = false;
		return 0;
	}
	void NewDiscCallback(void (*)()) {} // Initial detection is performed by DoCDVDopen; no hot swapping yet.
} // namespace

void PS4Disc::Prepare(std::unique_ptr<Reader> reader) { s_prepared = std::move(reader); }

const CDVD_API CDVDapi_Disc = {
	Close, Open, Precache, ReadTrack, GetBuffer, SubQ, GetTN, GetTD, GetTOC,
	DiskType, TrayStatus, TrayOpen, TrayClose, NewDiscCallback, ReadSector, GetDual};

