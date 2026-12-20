// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Disc -> ISO copy, see DiscCopyPS4.h. Needs proper testing on the console.
#include "DiscCopyPS4.h"
#include "ps4/core/ThreadAffinityPS4.h"

#include "fmt/format.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

extern void ProbeLog(const char* format, ...);
// libkernel's FreeBSD fstatfs. OpenOrbis' statvfs() calls statfs() into a stack buffer and never fills the
// caller's struct, so it always reported 0 bytes free (PKG-42).
extern "C" int _fstatfs(int fd, void* buffer);

namespace PS4DiscCopy
{
	namespace
	{
		uint64_t NowUs()
		{
			return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now().time_since_epoch()).count());
		}

		std::string GB(uint64_t bytes)
		{
			return fmt::format("{:.1f} GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
		}

		std::string Minutes(double seconds)
		{
			if (seconds < 90.0)
				return fmt::format("{:.0f} s", std::max(1.0, seconds));
			return fmt::format("{:.0f} min", seconds / 60.0);
		}

		// File name from the database title ("God of War II"), or the serial for an unknown disc.
		std::string FileStem(const std::string& title, const std::string& serial)
		{
			std::string stem = title.rfind("PS2 DVD - ", 0) == 0 ? serial : title;
			for (char& c : stem)
			{
				if (std::strchr("/\\:*?\"<>|", c) || static_cast<unsigned char>(c) < 32)
					c = ' ';
			}
			while (!stem.empty() && (stem.back() == ' ' || stem.back() == '.'))
				stem.pop_back();
			stem.erase(0, stem.find_first_not_of(' '));
			if (stem.size() > 120)
				stem.resize(120);
			return stem.empty() ? (serial.empty() ? std::string("PS2 disc") : serial) : stem;
		}

		// (AI-assisted) Free bytes for an unprivileged user, from the FreeBSD struct statfs: f_version (u32),
		// f_type (u32), f_flags, f_bsize, f_iosize, f_blocks, f_bfree (u64), f_bavail (i64). These first
		// fields have the same layout in every FreeBSD since 5.x. False when the answer looks wrong.
		bool FreeBytes(const char* directory, uint64_t* available)
		{
			const int fd = open(directory, O_RDONLY);
			if (fd < 0)
			{
				ProbeLog("Disc copy: open %s for statfs failed errno=%d\n", directory, errno);
				return false;
			}
			alignas(8) uint8_t buffer[4096] = {};
			const int result = _fstatfs(fd, buffer);
			const int error = errno;
			close(fd);
			uint32_t version = 0;
			uint64_t bsize = 0, blocks = 0, bfree = 0;
			int64_t bavail = 0;
			std::memcpy(&version, buffer + 0, 4);
			std::memcpy(&bsize, buffer + 16, 8);
			std::memcpy(&blocks, buffer + 32, 8);
			std::memcpy(&bfree, buffer + 40, 8);
			std::memcpy(&bavail, buffer + 48, 8);
			ProbeLog("Disc copy: fstatfs(%s)=%d errno=%d version=%08x bsize=%llu blocks=%llu bfree=%llu bavail=%lld\n",
				directory, result, result == 0 ? 0 : error, version, static_cast<unsigned long long>(bsize),
				static_cast<unsigned long long>(blocks), static_cast<unsigned long long>(bfree), static_cast<long long>(bavail));
			if (result != 0 || version != 0x20030518u || bsize == 0 || bsize > (1u << 20) || blocks == 0 ||
				bavail < 0 || static_cast<uint64_t>(bavail) > blocks)
				return false;
			*available = static_cast<uint64_t>(bavail) * bsize;
			return true;
		}

		bool WriteAll(int fd, const uint8_t* data, size_t size)
		{
			while (size)
			{
				const ssize_t written = write(fd, data, size);
				if (written < 0 && errno == EINTR)
					continue;
				if (written <= 0)
					return false;
				data += written;
				size -= static_cast<size_t>(written);
			}
			return true;
		}
	} // namespace

	Job::~Job()
	{
		if (m_active)
		{
			Cancel();
			pthread_join(m_thread, nullptr);
		}
	}

	bool Job::Start(std::unique_ptr<PS4Disc::Reader>& reader, const std::string& title, bool faster, std::string& error)
	{
		m_faster = faster;
		if (m_active)
		{
			error = "A copy is already running.";
			return false;
		}
		if (!reader)
		{
			error = "No disc detected. Insert a PS2 DVD and refresh.";
			return false;
		}
		const PS4Disc::Info& info = reader->GetInfo();
		mkdir(GamesDirectory, 0777); // usually there already
		const std::string stem = FileStem(title, info.serial);
		m_path = std::string(GamesDirectory) + "/" + stem + ".iso";
		m_part_path = m_path + ".part";
		m_serial = info.serial;
		struct stat existing{};
		if (stat(m_path.c_str(), &existing) == 0)
		{
			error = "Already copied: " + stem + ".iso is in the library.";
			return false;
		}
		const uint64_t bytes = static_cast<uint64_t>(info.sectors) * 2048;
		uint64_t available = 0;
		if (FreeBytes(GamesDirectory, &available))
		{
			ProbeLog("Disc copy: %s needs %llu bytes, %llu free on %s\n", info.serial.c_str(),
				static_cast<unsigned long long>(bytes), static_cast<unsigned long long>(available), GamesDirectory);
			if (available < bytes + (64ull << 20))
			{
				error = "Not enough free space: the ISO needs " + GB(bytes) + ", " + GB(available) + " is free.";
				return false;
			}
		}
		else
		{
			// Unknown: copy anyway; a full storage stops the copy with "storage is full" (ENOSPC).
			ProbeLog("Disc copy: free space unknown; continuing\n");
		}

		m_reader = std::move(reader);
		m_sectors_total = info.sectors;
		m_sectors_done.store(0, std::memory_order_relaxed);
		m_cancel.store(false, std::memory_order_relaxed);
		m_done.store(false, std::memory_order_relaxed);
		m_succeeded = m_cancelled = false;
		m_message.clear();
		m_start_us.store(NowUs(), std::memory_order_relaxed);
		pthread_attr_t attr;
		pthread_attr_init(&attr);
		pthread_attr_setstacksize(&attr, 512 * 1024);
		const int rc = pthread_create(&m_thread, &attr, &Job::Entry, this);
		pthread_attr_destroy(&attr);
		if (rc != 0)
		{
			reader = std::move(m_reader);
			error = "Could not start the copy.";
			return false;
		}
		m_active = true;
		ProbeLog("Disc copy: started %s (%s, %u sectors, dual=%d) -> %s\n", info.serial.c_str(), title.c_str(),
			info.sectors, info.dual_type, m_path.c_str());
		return true;
	}

	void* Job::Entry(void* context)
	{
		PS4ThreadAffinity::ConfineCurrentThreadToHelperCores("PS4 disc copy");
		static_cast<Job*>(context)->Run();
		return nullptr;
	}

	// (AI-assisted) As PS5SX2 does before a copy (ProsperoDiscSpeed.cpp): time the drive as it is, then Sony's 8.0x and 3.2x
	// settings on fresh parts of the disc, and copy at the fastest if it beats the drive as it was by 15%. PS5SX2 found its
	// drive stuck at 2.0x (2.72 MB/s, as ours: 2.6) whatever the read size; 3.2x read 4.45 MB/s there, 8.0x was refused from
	// an app. Needs proper testing on the PS4 drive.
	void Job::ChooseSpeed()
	{
		m_speed_text.clear();
		if (!m_faster)
		{
			ProbeLog("Disc copy: drive speed left as it is (Settings > Disc read speed)\n");
			return;
		}
		ProbeLog("Disc copy: drive %s\n", m_reader->DriveName().c_str());
		constexpr uint32_t first = 64 * 512, step = 24 * 512; // 64 MiB in, then 24 MiB further for each setting
		const double base = m_reader->TimeReads(first, 8);
		ProbeLog("Disc copy: drive as it is: %.2f MB/s\n", base);
		struct Setting { uint8_t rotation; uint16_t speed; const char* name; };
		static constexpr Setting settings[] = {{1, 0x80, "8.0x"}, {0, 0x32, "3.2x"}};
		double best = base;
		int best_index = -1;
		for (int i = 0; i < 2; i++)
		{
			if (m_cancel.load(std::memory_order_relaxed))
				return;
			if (!m_reader->SetSpeed(settings[i].rotation, settings[i].speed))
				continue;
			const double mbs = m_reader->TimeReads(first + static_cast<uint32_t>(i + 1) * step, 8);
			ProbeLog("Disc copy: at %s: %.2f MB/s\n", settings[i].name, mbs);
			if (mbs > best)
			{
				best = mbs;
				best_index = i;
			}
		}
		if (best_index >= 0 && best > base * 1.15)
		{
			const Setting& chosen = settings[best_index];
			if (m_reader->SetSpeed(chosen.rotation, chosen.speed))
			{
				m_speed_text = fmt::format("{}, {:.1f} MB/s", chosen.name, best);
				ProbeLog("Disc copy: copying at %s (%.2f MB/s; as it was %.2f MB/s)\n", chosen.name, best, base);
				return;
			}
		}
		ProbeLog("Disc copy: no faster setting (best %.2f MB/s, as it was %.2f MB/s): drive back to 2.0x\n", best, base);
		m_reader->SetSpeed(0, 0x20);
	}

	void Job::Run()
	{
		const int fd = open(m_part_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
		if (fd < 0)
		{
			m_message = fmt::format("Could not create {} ({}).", m_part_path, std::strerror(errno));
			ProbeLog("Disc copy: %s\n", m_message.c_str());
			m_done.store(true, std::memory_order_release);
			return;
		}
		m_choosing.store(true, std::memory_order_relaxed);
		ChooseSpeed();
		m_choosing.store(false, std::memory_order_relaxed);
		m_start_us.store(NowUs(), std::memory_order_relaxed); // the rate and time left count from the copy itself
		const uint32_t chunk = std::min<uint32_t>(m_reader->CopyChunk(), 32);
		std::vector<uint8_t> buffer(static_cast<size_t>(chunk) * 2048);
		bool ok = true;
		unsigned next_percent_log = 5;
		for (uint32_t sector = 0; sector < m_sectors_total;)
		{
			if (m_cancel.load(std::memory_order_relaxed))
			{
				m_cancelled = true;
				ok = false;
				m_message = "Copy cancelled. Nothing was kept.";
				break;
			}
			const uint32_t count = std::min(chunk, m_sectors_total - sector);
			uint32_t bad = sector;
			std::string error;
			if (!m_reader->ReadForCopy(sector, count, buffer.data(), &bad, error))
			{
				ok = false;
				m_message = fmt::format("Copy failed at sector {} of {} ({}%): {} Nothing was kept.", bad, m_sectors_total,
					static_cast<unsigned>(static_cast<uint64_t>(bad) * 100 / m_sectors_total), error);
				break;
			}
			if (!WriteAll(fd, buffer.data(), static_cast<size_t>(count) * 2048))
			{
				ok = false;
				const int code = errno;
				m_message = code == ENOSPC ? "The PS4 storage is full. Nothing was kept." :
				                             fmt::format("Could not write the ISO ({}). Nothing was kept.", std::strerror(code));
				break;
			}
			sector += count;
			m_sectors_done.store(sector, std::memory_order_relaxed);
			const unsigned percent = static_cast<unsigned>(static_cast<uint64_t>(sector) * 100 / m_sectors_total);
			if (percent >= next_percent_log)
			{
				const double seconds = static_cast<double>(NowUs() - m_start_us.load(std::memory_order_relaxed)) / 1e6;
				ProbeLog("Disc copy: %u%% (%u/%u sectors) %.1f MB/s\n", percent, sector, m_sectors_total,
					static_cast<double>(sector) * 2048.0 / (1024.0 * 1024.0) / std::max(seconds, 0.001));
				next_percent_log = percent + 5;
			}
		}
		if (ok && fsync(fd) != 0)
		{
			ok = false;
			m_message = fmt::format("Could not finish the ISO ({}). Nothing was kept.", std::strerror(errno));
		}
		close(fd);
		if (ok && std::rename(m_part_path.c_str(), m_path.c_str()) != 0)
		{
			ok = false;
			m_message = fmt::format("Could not rename the ISO ({}). Nothing was kept.", std::strerror(errno));
		}
		if (!ok)
		{
			unlink(m_part_path.c_str());
		}
		else
		{
			const double seconds = static_cast<double>(NowUs() - m_start_us.load(std::memory_order_relaxed)) / 1e6;
			m_succeeded = true;
			m_message = "Copied to " + m_path + " (" + GB(static_cast<uint64_t>(m_sectors_total) * 2048) + " in " +
			            Minutes(seconds) + (m_speed_text.empty() ? std::string() : ", drive at " + m_speed_text) + ").";
		}
		ProbeLog("Disc copy: %s\n", m_message.c_str());
		m_reader.reset(); // release the drive before the menu probes it again
		m_done.store(true, std::memory_order_release);
	}

	bool Job::Collect()
	{
		if (!m_active || !m_done.load(std::memory_order_acquire))
			return false;
		pthread_join(m_thread, nullptr);
		m_active = false;
		return true;
	}

	std::string Job::ProgressText() const
	{
		if (m_choosing.load(std::memory_order_relaxed))
			return "Measuring the drive's read speed before the copy...";
		const uint32_t done = m_sectors_done.load(std::memory_order_relaxed);
		const uint64_t done_bytes = static_cast<uint64_t>(done) * 2048;
		const uint64_t total_bytes = static_cast<uint64_t>(m_sectors_total) * 2048;
		const unsigned percent = m_sectors_total ? static_cast<unsigned>(static_cast<uint64_t>(done) * 100 / m_sectors_total) : 0;
		const double seconds = static_cast<double>(NowUs() - m_start_us.load(std::memory_order_relaxed)) / 1e6;
		const double rate = seconds > 0.5 ? static_cast<double>(done_bytes) / seconds : 0.0;
		std::string text = fmt::format("Copying to ISO: {}% ({} of {})", percent, GB(done_bytes), GB(total_bytes));
		if (rate > 0.0 && done > 0)
			text += fmt::format(", {:.1f} MB/s, about {} left", rate / (1024.0 * 1024.0),
				Minutes(static_cast<double>(total_bytes - done_bytes) / rate));
		if (m_cancel.load(std::memory_order_relaxed))
			text += " - cancelling...";
		return text;
	}
} // namespace PS4DiscCopy
