// SPDX-License-Identifier: GPL-3.0+
#pragma once
#include "GamePlatform.h"
#include <atomic>
#include <cstddef>
#include <pthread.h>
#include <string>
#include <vector>

// Shared native HTTPS path used by covers and the release checker. Keeping one
// SceHttp context avoids reinitializing SceNet/SceSsl when both run together.
// The one SceHttp context of the process (negative on failure).
int PS4HttpContext();

namespace PS4CoverHttp
{
	bool Get(const std::string& url, const char* user_agent, std::vector<unsigned char>& bytes,
		size_t max_bytes);
}

// (AI-assisted) Cover cache: flat covers (JPEG) and, when chosen in Settings, 3D covers (PNG).
inline constexpr const char* CoverCacheDirectory = "/data/PS4SX2/covers";
inline constexpr const char* Cover3DCacheDirectory = "/data/PS4SX2/covers/3d";

// (AI-assisted) One menu-owned request; no detached work or GPU access.
// Covers come from github.com/xlenore/ps2-covers (psx-covers for PS1): covers/3d/<serial>.png when
// three_d is set, else or as fallback covers/default/<serial>.jpg.
class DiscCoverDownload
{
public:
	~DiscCoverDownload();
	// cache_name is the launcher title stem. When omitted, the serial is used.
	bool Start(const std::string& serial, const std::string& cache_name = {}, GamePlatform platform = GamePlatform::PS2,
		bool three_d = false);
	bool Collect();
	void Cancel() { m_cancel.store(true); }
	bool Active() const { return m_active; }
	const std::string& Serial() const { return m_serial; }
	bool Succeeded() const { return m_success; } // Read only after Collect().
	bool Got3D() const { return m_got_3d; } // the 3D cover was stored; read only after Collect().
private:
	void Run();
	pthread_t m_thread{};
	std::atomic<bool> m_cancel{false}, m_done{false};
	bool m_active = false, m_success = false, m_three_d = false, m_got_3d = false;
	std::string m_serial;
	std::string m_cache_name;
	GamePlatform m_platform = GamePlatform::PS2;
};


