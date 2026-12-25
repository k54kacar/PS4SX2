// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) See IOPProfilePS4.h.
#include "IOPProfilePS4.h"

#include "IopMem.h"

#include <algorithm>
#include <array>
#include <atomic>

namespace PS4IOPProfile
{
	State s_state;

	namespace
	{
		struct Bucket
		{
			std::uint32_t pc = 0;
			std::uint32_t hits = 0;
		};
		constexpr unsigned BucketCount = 64;
		std::array<Bucket, BucketCount> s_buckets{};
		std::uint32_t s_sample_counter = 0, s_samples = 0, s_dropped = 0;
		std::atomic<bool> s_reset{false};
		std::uint64_t s_prev_exec = 0, s_prev_event = 0, s_prev_spu2 = 0, s_prev_slices = 0, s_prev_cycles = 0;
	} // namespace

	void SampleSliceEnd(std::uint32_t iop_pc)
	{
		if (s_reset.load(std::memory_order_relaxed)) // a plain read: this runs ~200,000 times a second
		{
			s_reset.store(false, std::memory_order_relaxed);
			s_buckets = {};
			s_samples = s_dropped = 0;
		}
		if ((++s_sample_counter & 7) != 0)
			return;
		s_samples++;
		const unsigned start = (iop_pc >> 2) % BucketCount;
		for (unsigned i = 0; i < 8; i++)
		{
			Bucket& bucket = s_buckets[(start + i) % BucketCount];
			if (bucket.hits == 0 || bucket.pc == iop_pc)
			{
				bucket.pc = iop_pc;
				bucket.hits++;
				return;
			}
		}
		s_dropped++;
	}

	// IOP RAM (2 MB, any segment) and BIOS ROM only: never read a hardware register from the logger thread.
	static std::uint32_t Word(std::uint32_t address)
	{
		const std::uint32_t physical = address & 0x1fffffff;
		if (physical < 0x200000 || (physical >= 0x1fc00000 && physical < 0x20000000))
			return iopMemRead32(address);
		return 0;
	}

	void LogInterval(double seconds, void (*log)(const char*, ...))
	{
		if (!s_state.enabled || seconds <= 0.0)
			return;
		constexpr double tsc_per_ms = 1.6e6; // rough: Jaguar TSC ~1.6 GHz
		const std::uint64_t exec = s_state.exec_ticks - s_prev_exec, event = s_state.event_ticks - s_prev_event;
		const std::uint64_t spu2 = s_state.spu2_ticks - s_prev_spu2, slices = s_state.slices - s_prev_slices;
		const std::uint64_t cycles = s_state.iop_cycles - s_prev_cycles;
		s_prev_exec = s_state.exec_ticks;
		s_prev_event = s_state.event_ticks;
		s_prev_spu2 = s_state.spu2_ticks;
		s_prev_slices = s_state.slices;
		s_prev_cycles = s_state.iop_cycles;
		log("IOP profile: interval=%.2f code_ms_per_s=%.1f event_test_ms_per_s=%.1f spu2_ms_per_s=%.1f (part of both) "
			"slices_per_s=%.0f iop_Mcycles_per_s=%.2f\n",
			seconds, exec / tsc_per_ms / seconds, event / tsc_per_ms / seconds, spu2 / tsc_per_ms / seconds,
			slices / seconds, cycles / 1e6 / seconds);
		// Snapshot of the PC histogram (racy read, fine for a profile), top 8.
		std::array<Bucket, BucketCount> copy = s_buckets;
		const std::uint32_t samples = s_samples, dropped = s_dropped;
		s_reset.store(true, std::memory_order_release);
		std::sort(copy.begin(), copy.end(), [](const Bucket& a, const Bucket& b) { return a.hits > b.hits; });
		log("IOP slice ends: samples=%u dropped=%u\n", samples, dropped);
		for (unsigned i = 0; i < 8 && copy[i].hits != 0; i++)
		{
			const std::uint32_t pc = copy[i].pc & ~3u;
			log("IOP slice end: pc=%08x hits=%u share_pct=%.1f code=%08x %08x %08x %08x %08x %08x\n", copy[i].pc,
				copy[i].hits, samples ? 100.0 * copy[i].hits / samples : 0.0, Word(pc - 8), Word(pc - 4), Word(pc), Word(pc + 4),
				Word(pc + 8), Word(pc + 12));
		}
	}
} // namespace PS4IOPProfile
