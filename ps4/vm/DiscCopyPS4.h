// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Copies the PS2 DVD in the drive to an ISO in /data/PS4SX2/games (like multiMAN/webMAN),
// on a worker thread, while the library menu stays usable. The image is written as "<name>.iso.part" and
// renamed when every sector was read; a failed or cancelled copy removes the part file. Library menu
// (CPU thread) only. Needs proper testing on the console.
#pragma once

#include "PhysicalDisc.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <pthread.h>
#include <string>

namespace PS4DiscCopy
{
	inline constexpr const char* GamesDirectory = "/data/PS4SX2/games";

	class Job
	{
	public:
		~Job();

		// Takes the probed reader. False (reader kept by the caller) with a message when the copy cannot
		// start: file already there, not enough free space, folder not writable.
		// faster: try Sony's drive speed command first (Settings > Disc read speed).
		bool Start(std::unique_ptr<PS4Disc::Reader>& reader, const std::string& title, bool faster, std::string& error);
		bool Active() const { return m_active; }
		// True once, when the worker has finished. The reader is released then.
		bool Collect();
		void Cancel() { m_cancel.store(true, std::memory_order_relaxed); }

		// While active: "Copying to ISO: 37% (1.6 of 4.3 GB), 11.2 MB/s, about 4 min left".
		std::string ProgressText() const;
		unsigned Permille() const
		{
			return m_sectors_total ? static_cast<unsigned>(static_cast<uint64_t>(m_sectors_done.load(std::memory_order_relaxed)) * 1000 / m_sectors_total) : 0;
		}
		// After Collect.
		bool Succeeded() const { return m_succeeded; }
		bool Cancelled() const { return m_cancelled; }
		const std::string& Message() const { return m_message; }
		const std::string& Path() const { return m_path; }
		const std::string& Serial() const { return m_serial; }

	private:
		static void* Entry(void* context);
		void Run();
		void ChooseSpeed();

		pthread_t m_thread{};
		bool m_active = false;
		std::atomic<bool> m_done{false};
		std::atomic<bool> m_cancel{false};
		std::atomic<uint32_t> m_sectors_done{0};
		uint32_t m_sectors_total = 0;
		std::atomic<uint64_t> m_start_us{0};
		std::atomic<bool> m_choosing{false}; // timing the drive speeds before the copy
		std::unique_ptr<PS4Disc::Reader> m_reader;
		std::string m_path, m_part_path, m_serial;
		bool m_succeeded = false, m_cancelled = false, m_faster = true;
		std::string m_speed_text; // "3.2x, 4.4 MB/s" for the result line
		std::string m_message;
	};
} // namespace PS4DiscCopy
