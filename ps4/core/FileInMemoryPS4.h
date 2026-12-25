// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) A whole file read into memory by a helper thread, for data that is needed in small pieces at moments
// that must not wait for the hard disk. Used for the compiled shaders (VKShaderCache.cpp, 11 MB): the first time a game
// used an effect, the GS thread read its shader from the disk, and the first shot in 24 The Game stood still for 80 ms.
// Until the thread is done, and for what was added to the file later, Copy says no and the caller reads the file itself.
#pragma once

#include "ThreadAffinityPS4.h"
#include "common/Pcsx2Defs.h"
#include "common/Threading.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <utility>

extern void ProbeLog(const char* format, ...);

class PS4FileInMemory
{
public:
	PS4FileInMemory() = default;
	~PS4FileInMemory() { Stop(); }
	PS4FileInMemory(const PS4FileInMemory&) = delete;
	PS4FileInMemory& operator=(const PS4FileInMemory&) = delete;

	void Start(const std::string& filename)
	{
		Stop();
		m_stop.store(false, std::memory_order_relaxed);
		m_thread.SetStackSize(256 * 1024);
		m_thread.Start([this, filename]() { Read(filename); });
	}

	// Waits for the thread and frees the memory.
	void Stop()
	{
		if (m_thread.Joinable())
		{
			m_stop.store(true, std::memory_order_relaxed);
			m_thread.Join();
		}
		m_ready.store(false, std::memory_order_relaxed);
		m_data.reset();
		m_size = 0;
	}

	bool Copy(u64 offset, void* to, u64 size) const
	{
		if (!m_ready.load(std::memory_order_acquire) || size > m_size || offset > m_size - size)
			return false;
		std::memcpy(to, m_data.get() + offset, size);
		return true;
	}

private:
	static constexpr u64 LargestFile = 64 * 1024 * 1024;

	void Read(const std::string& filename)
	{
		PS4ThreadAffinity::ConfineCurrentThreadToHelperCores("PS4 file reader");
		std::FILE* const file = std::fopen(filename.c_str(), "rb");
		if (!file)
			return;
		const long end = std::fseek(file, 0, SEEK_END) == 0 ? std::ftell(file) : -1;
		std::unique_ptr<u8[]> data;
		if (end > 0 && static_cast<u64>(end) <= LargestFile && std::fseek(file, 0, SEEK_SET) == 0)
			data.reset(new (std::nothrow) u8[static_cast<size_t>(end)]);
		u64 done = 0;
		while (data && done < static_cast<u64>(end) && !m_stop.load(std::memory_order_relaxed))
		{
			const size_t part = static_cast<size_t>(std::min<u64>(static_cast<u64>(end) - done, 1024 * 1024));
			if (std::fread(data.get() + done, 1, part, file) != part)
				break;
			done += part;
		}
		std::fclose(file);
		const bool complete = data && done == static_cast<u64>(end);
		if (complete)
		{
			m_data = std::move(data);
			m_size = done;
			m_ready.store(true, std::memory_order_release);
		}
		ProbeLog("File in memory: %s, %llu bytes, %s\n", filename.c_str(), static_cast<unsigned long long>(done),
			complete ? "complete" : "not complete, read from the disk when needed");
	}

	Threading::Thread m_thread;
	std::unique_ptr<u8[]> m_data; // the thread's until m_ready
	u64 m_size = 0;
	std::atomic<bool> m_ready{false};
	std::atomic<bool> m_stop{false};
};

// Where the GS thread got the compiled shaders since the last log line ("Shader file", ps4/vm/main.cpp).
namespace PS4ShaderFile
{
	inline std::atomic<u32> s_from_memory{0}, s_from_disk{0};
	inline std::atomic<u64> s_disk_ticks{0}, s_disk_longest{0}; // time stamp counter, ~1.6 GHz
	inline void ReadFromDisk(u64 ticks)
	{
		s_from_disk.fetch_add(1, std::memory_order_relaxed);
		s_disk_ticks.fetch_add(ticks, std::memory_order_relaxed);
		if (ticks > s_disk_longest.load(std::memory_order_relaxed))
			s_disk_longest.store(ticks, std::memory_order_relaxed);
	}
} // namespace PS4ShaderFile
