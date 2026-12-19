// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) PlayTuned: profile-guided optimisation (PGO) for the PS4 build, after PS5SX2's
// PlayTuned (Swordpdf/PS5SX2, ps5/playtuned). A record build (CMake PCSX2_VM_PGO=record) counts
// which code runs while games are played and writes the counts to
// /data/PS4SX2/playtuned/ps4sx2-<start time>-<pid>.profraw: every minute and when the app leaves.
// Each write replaces the previous one (the counts are totals since the app started), through a
// temporary file, so a crash during a write keeps the last good file. A use build
// (PCSX2_VM_PGO=use) is compiled with the merged counts (ps4/playtuned/README.md).
// In other builds every function here does nothing.
#pragma once

namespace PS4PlayTuned
{
	inline constexpr const char* Folder = "/data/PS4SX2/playtuned";

	// "record", "use" or "off": which kind of build this is.
	const char* Mode();

	// Names this run's counts file and starts the once-a-minute writer (record builds only).
	// Call once, after the logger and after the main thread's helper-core mask is set.
	void Start();

	// Writes the counts so far; `why` goes into the log line.
	void Write(const char* why);

	// Stops the writer thread and writes a last time.
	void Stop();
} // namespace PS4PlayTuned
