// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) PlayTuned (PGO) writer for the PS4 build; see PlayTunedPS4.h.
// Based on PS5SX2's OrbisPlayTuned.cpp (Swordpdf/PS5SX2, GPL-3.0-or-later).
#include "PlayTunedPS4.h"

extern void ProbeLog(const char*, ...);

#ifdef PS4SX2_PGO_RECORD

#include <sys/stat.h>
#include <unistd.h>

#include <pthread.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string>

// LLVM's profile runtime (ps4/playtuned/profile-runtime.cmake, linked into record builds only).
extern "C" int __llvm_profile_write_file(void);
extern "C" void __llvm_profile_set_filename(const char* name);

namespace
{
	pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
	pthread_cond_t s_wake = PTHREAD_COND_INITIALIZER;
	pthread_t s_thread;
	bool s_thread_running = false;
	bool s_stopping = false;
	bool s_started = false;
	unsigned s_writes = 0;
	std::string s_tmp, s_final;

	constexpr const char* EarlyFile = "/data/PS4SX2/playtuned/start.profraw.tmp";

	// Runs before the profile runtime's own constructor (default priority), which reads
	// LLVM_PROFILE_FILE and creates that file: keep it in our folder, not in the read-only /app0.
	__attribute__((constructor(101))) void PlayTunedBeforeTheRuntime()
	{
		mkdir("/data/PS4SX2", 0777);
		mkdir(PS4PlayTuned::Folder, 0777);
		setenv("LLVM_PROFILE_FILE", EarlyFile, 1);
	}

	// Caller holds s_lock.
	void WriteLocked(const char* why)
	{
		if (!s_started)
			return;
		unlink(s_tmp.c_str()); // the runtime appends to an existing file: start a new one
		const int rc = __llvm_profile_write_file();
		struct stat st = {};
		const bool ok = rc == 0 && stat(s_tmp.c_str(), &st) == 0 && st.st_size > 0 &&
						rename(s_tmp.c_str(), s_final.c_str()) == 0;
		s_writes++;
		// The first three writes, every failure and every tenth write (one a minute would fill the log).
		if (!ok || s_writes <= 3 || s_writes % 10 == 0)
		{
			ProbeLog("PGO: %s: %s (write %u, %lld bytes, rc=%d errno=%d)\n", why ? why : "?",
				ok ? "counts written" : "write FAILED", s_writes, static_cast<long long>(st.st_size), rc, errno);
		}
	}

	void* WriterThread(void*)
	{
		pthread_mutex_lock(&s_lock);
		while (!s_stopping)
		{
			timespec deadline = {};
			clock_gettime(CLOCK_REALTIME, &deadline);
			deadline.tv_sec += 60;
			int wait = 0;
			while (!s_stopping && wait != ETIMEDOUT)
			{
				wait = pthread_cond_timedwait(&s_wake, &s_lock, &deadline);
				if (wait != 0 && wait != ETIMEDOUT)
				{
					// The wait itself failed: sleep the minute without the lock instead.
					pthread_mutex_unlock(&s_lock);
					sleep(60);
					pthread_mutex_lock(&s_lock);
					break;
				}
			}
			if (!s_stopping)
				WriteLocked("every minute");
		}
		pthread_mutex_unlock(&s_lock);
		return nullptr;
	}
} // namespace

const char* PS4PlayTuned::Mode()
{
	return "record";
}

void PS4PlayTuned::Start()
{
	pthread_mutex_lock(&s_lock);
	if (s_started)
	{
		pthread_mutex_unlock(&s_lock);
		return;
	}
	s_started = true;
	mkdir(Folder, 0777);
	char name[160];
	std::snprintf(name, sizeof(name), "%s/ps4sx2-%lld-%d.profraw", Folder, static_cast<long long>(time(nullptr)),
		static_cast<int>(getpid()));
	s_final = name;
	s_tmp = s_final + ".tmp";
	__llvm_profile_set_filename(s_tmp.c_str());
	unlink(EarlyFile);
	// Created from the main thread after its helper-core mask: stays off the EE/VU1/GS/audio cores.
	s_thread_running = pthread_create(&s_thread, nullptr, WriterThread, nullptr) == 0;
	ProbeLog("PGO: record build (PlayTuned). Counts go to %s every minute and on exit; writer thread=%d\n",
		s_final.c_str(), s_thread_running ? 1 : 0);
	pthread_mutex_unlock(&s_lock);
}

void PS4PlayTuned::Write(const char* why)
{
	pthread_mutex_lock(&s_lock);
	WriteLocked(why);
	pthread_mutex_unlock(&s_lock);
}

void PS4PlayTuned::Stop()
{
	pthread_mutex_lock(&s_lock);
	s_stopping = true;
	pthread_cond_broadcast(&s_wake);
	const bool join = s_thread_running;
	s_thread_running = false;
	pthread_mutex_unlock(&s_lock);
	if (join)
		pthread_join(s_thread, nullptr);
	Write("exit");
}

#else

const char* PS4PlayTuned::Mode()
{
#ifdef PS4SX2_PGO_USE
	return "use";
#else
	return "off";
#endif
}

void PS4PlayTuned::Start()
{
#ifdef PS4SX2_PGO_USE
	ProbeLog("PGO: optimized build (PlayTuned profile %s)\n", PS4SX2_PGO_USE);
#else
	ProbeLog("PGO: off (plain build)\n");
#endif
}

void PS4PlayTuned::Write(const char*)
{
}

void PS4PlayTuned::Stop()
{
}

#endif
