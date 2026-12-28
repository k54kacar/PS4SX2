// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

// (AI-assisted) The data for a VU1 program, unpacked before that program's turn on another processor core.
//
// The EE thread puts what the game sends to VU1 in a ring: unpacks (packed data for VU1's memory) and commands such as
// "start a program". The VU1 thread does all of it in that order. In a fight of God of War II that is 12,500 unpacks and
// 2,100 programs a frame, 6.8 MB of unpacked data, and the unpacks took 15 to 19% of the VU1 thread, which was the only
// thread without time left (build 90).
//
// Now a helper thread goes through the ring ahead of the VU1 thread. It unpacks into pictures of VU1's memory (Batch: all
// unpacks up to the next other command), never into the memory itself: a program that is still running may use that. When the
// VU1 thread gets to those unpacks, it copies what they wrote and goes on behind them. So VU1's memory changes at the same
// moment and in the same order as before; only the work of unpacking is done earlier, elsewhere.
//
// - s_shared.pos is where the unpacking has got to. It is at or after the VU1 thread's own place. Only who has the lock moves
//   it, and only who has the lock unpacks (the code cache, vif.MaskRow and vif.MaskCol of vu1Thread belong to the lock).
// - Is the helper thread not ahead (asleep, or no batch free), then the VU1 thread takes the lock and unpacks itself, straight
//   into the memory, as before. For the lock it waits as long as the helper thread needs for one unpack; longer only if the
//   system takes the helper thread off its core just then (counted: longest_wait).
// - Some unpacks are always left to the VU1 thread: those that go past the end of the memory, that leave parts of a quadword
//   as they are (write protect), or that fill (WL > CL). The game of the measurement has none of them.
//
// The functions of the VU1 and helper thread are in pcsx2/MTVU.cpp. Off with /data/PS4SX2/vm-no-unpack-ahead, read when the
// app starts (ps4/vm/main.cpp). To try other sizes: a file vm-unpack-ahead with two numbers, the batches (2 to 64) and the
// time in microseconds that the helper thread sleeps when there is nothing to do. Needs proper testing on other games.

#include "common/Pcsx2Defs.h"

#include <atomic>
#include <immintrin.h>

namespace PS4UnpackAhead
{
	inline bool s_on = false;

	static constexpr u32 QUADS = 1024; // VU1's memory in quadwords
	static constexpr u32 MAX_BATCHES = 64;
	inline u32 s_batches = MAX_BATCHES; // in use
	inline u32 s_sleep_us = 100;

	struct Run // quadwords next to each other that were written
	{
		u16 first, count;
	};

	// The unpacks between two other commands.
	struct alignas(64) Batch
	{
		s32 start = 0, end = 0; // from where to where in the ring, in words
		u32 runs = 0;
		u64 written[QUADS / 64] = {}; // a bit per quadword
		Run run[QUADS / 2] = {};
	};

	// The pictures. Each is a little longer than the memory, so that the same place in two of them is not at the same place
	// in the caches: a cache has room for only 8 (L1) or 16 (L2) of those.
	struct alignas(64) Picture
	{
		u8 mem[QUADS * 16];
		u8 apart[33 * 64];
	};
	inline Batch s_batch[MAX_BATCHES];
	inline Picture s_picture[MAX_BATCHES];

	// Batches are used in turn: [taken, closed) wait for the VU1 thread, and with `open` the helper thread is still at `closed`.
	struct Shared
	{
		alignas(64) std::atomic<u32> lock{0};
		std::atomic<u32> wanted{0}; // the VU1 thread waits for the lock
		alignas(64) std::atomic<s32> pos{0}; // place in the ring of the next record that has not been unpacked or passed
		std::atomic<u32> closed{0};
		bool open = false; // belongs to the lock
		alignas(64) std::atomic<u32> taken{0}; // written by the VU1 thread
	};
	inline Shared s_shared;

	// Read by the log (ps4/vm/main.cpp), each written by one thread.
	struct Counters
	{
		alignas(64) std::atomic<u64> ahead{0}; // unpacks by the helper thread
		std::atomic<u64> left{0}; // times that it stopped for one that it leaves to the VU1 thread
		std::atomic<u64> sleeps{0};
		alignas(64) std::atomic<u64> self{0}; // unpacks by the VU1 thread
		std::atomic<u64> batches{0}, quads{0}, runs{0}; // copied by the VU1 thread
		std::atomic<u64> waits{0}, wait_ticks{0}, longest_wait{0}; // for the lock
	};
	inline Counters s_count;
	static __forceinline void Add(std::atomic<u64>& counter, u64 value)
	{
		counter.store(counter.load(std::memory_order_relaxed) + value, std::memory_order_relaxed);
	}

	// The owner of the VU1 thread's side: the VU1 thread, or the EE thread while the VU1 thread has nothing to do.
	static inline void Lock()
	{
		Shared& s = s_shared;
		if (s.lock.exchange(1, std::memory_order_acquire) == 0)
			return;
		const u64 start = __rdtsc();
		s.wanted.store(1, std::memory_order_relaxed);
		do
		{
			while (s.lock.load(std::memory_order_relaxed) != 0)
				_mm_pause();
		} while (s.lock.exchange(1, std::memory_order_acquire) != 0);
		s.wanted.store(0, std::memory_order_relaxed);
		const u64 ticks = __rdtsc() - start;
		Add(s_count.waits, 1);
		Add(s_count.wait_ticks, ticks);
		if (ticks > s_count.longest_wait.load(std::memory_order_relaxed))
			s_count.longest_wait.store(ticks, std::memory_order_relaxed);
	}

	// The helper thread: only when nobody else has it or waits for it.
	static __forceinline bool TryLock()
	{
		Shared& s = s_shared;
		return s.wanted.load(std::memory_order_relaxed) == 0 && s.lock.load(std::memory_order_relaxed) == 0 &&
			s.lock.exchange(1, std::memory_order_acquire) == 0;
	}

	static __forceinline void Unlock() { s_shared.lock.store(0, std::memory_order_release); }

	// Notes `count` quadwords from `first` on as written; they do not go past the end.
	static __forceinline void Mark(u64* written, u32 first, u32 count)
	{
		u32 word = first / 64;
		const u32 bit = first % 64;
		if (bit + count <= 64) // count is 1 or more
		{
			written[word] |= (~0ull >> (64 - count)) << bit;
			return;
		}
		written[word++] |= ~0ull << bit;
		for (count -= 64 - bit; count >= 64; count -= 64)
			written[word++] = ~0ull;
		if (count != 0)
			written[word] |= ~0ull >> (64 - count);
	}

	// The same for an unpack: `num` quadwords, `wl` of every `cl` (cl >= wl >= 1).
	static __forceinline void Mark(u64* written, u32 first, u32 num, u32 cl, u32 wl)
	{
		if (cl == wl || num <= wl)
		{
			Mark(written, first, num);
			return;
		}
		if (wl == 1)
		{
			for (; num != 0; num--, first += cl)
				written[first / 64] |= 1ull << (first % 64);
			return;
		}
		for (; num > wl; num -= wl, first += cl)
			Mark(written, first, wl);
		Mark(written, first, num);
	}

	// How far an unpack reaches from its first quadword.
	static __forceinline u32 Reach(u32 num, u32 cl, u32 wl) { return num + (num - 1) / wl * (cl - wl); }

	// Whether the helper thread may do this unpack. `size` is nVifT of its kind (0: no such kind), `num` 1 to 256.
	static __forceinline bool Simple(u32 cmd, u32 size, u32 mask, u32 first, u32 num, u32 cl, u32 wl)
	{
		if (size == 0 || wl == 0 || cl < wl)
			return false;
		if ((cmd & 0x10) != 0 && (mask & (mask >> 1) & 0x55555555) != 0) // some part is write protected
			return false;
		return first + Reach(num, cl, wl) <= QUADS;
	}

	static __forceinline void OpenBatch(Batch& b, s32 at)
	{
		b.start = b.end = at;
		for (u64& word : b.written)
			word = 0;
	}

	// The written quadwords as runs, so that the VU1 thread has little left to do.
	static inline void MakeRuns(Batch& b)
	{
		u32 runs = 0, first = 0;
		bool in_run = false;
		for (u32 word = 0; word < QUADS / 64; word++)
		{
			// Every bit that differs from the one before it is where a run starts or ends.
			const u64 bits = b.written[word];
			u64 edges = bits ^ ((bits << 1) | static_cast<u64>(in_run));
			for (; edges != 0; edges &= edges - 1)
			{
				const u32 at = word * 64 + static_cast<u32>(_tzcnt_u64(edges));
				if (in_run)
				{
					b.run[runs].first = static_cast<u16>(first);
					b.run[runs++].count = static_cast<u16>(at - first);
				}
				first = at;
				in_run = !in_run;
			}
		}
		if (in_run)
		{
			b.run[runs].first = static_cast<u16>(first);
			b.run[runs++].count = static_cast<u16>(QUADS - first);
		}
		b.runs = runs;
	}

	// With the lock: the open batch is ready for the VU1 thread.
	static __forceinline void CloseBatch()
	{
		Shared& s = s_shared;
		const u32 closed = s.closed.load(std::memory_order_relaxed);
		MakeRuns(s_batch[closed % MAX_BATCHES]);
		s.open = false;
		s.closed.store(closed + 1, std::memory_order_release);
	}

	// Copies what the batch wrote to VU1's memory. Returns the number of quadwords.
	static inline u32 CopyBatch(const Batch& b, const u8* picture, u8* mem)
	{
		u32 quads = 0;
		for (u32 i = 0; i < b.runs; i++)
		{
			const u32 at = b.run[i].first * 16u;
			u32 left = b.run[i].count;
			const __m128i* from = reinterpret_cast<const __m128i*>(picture + at);
			__m128i* to = reinterpret_cast<__m128i*>(mem + at);
			quads += left;
			for (; left >= 4; left -= 4, from += 4, to += 4)
			{
				_mm_prefetch(reinterpret_cast<const char*>(from + 16), _MM_HINT_T0); // 256 bytes ahead: the picture is in L2
				const __m128i a0 = _mm_load_si128(from), a1 = _mm_load_si128(from + 1);
				const __m128i a2 = _mm_load_si128(from + 2), a3 = _mm_load_si128(from + 3);
				_mm_store_si128(to, a0);
				_mm_store_si128(to + 1, a1);
				_mm_store_si128(to + 2, a2);
				_mm_store_si128(to + 3, a3);
			}
			for (; left != 0; left--)
				_mm_store_si128(to++, _mm_load_si128(from++));
		}
		return quads;
	}
} // namespace PS4UnpackAhead
