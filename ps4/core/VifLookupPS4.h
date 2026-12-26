// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

// (AI-assisted) A small table in front of the search for a translated VIF unpack.
//
// Every VIF unpack looks up its translated code by four properties (HashBucket, Vif_HashBucket.h). That reads one of 65536
// pointers and then a list elsewhere in memory: two places that are rarely in the cache, while the VU1 thread does this about
// 440,000 times a second in a fight of God of War II (3.4% of that thread, almost half of it waiting for those two reads).
// The unpacks of a game are few, so this keeps the last ones, with all that the caller needs in one cache line.
//
// Off with /data/PS4SX2/vm-no-vif-lookup, read when the app starts (ps4/vm/main.cpp).

#include "common/Pcsx2Defs.h"

#include <cstring>

namespace PS4VifLookup
{
	inline bool s_on = false;

	struct alignas(32) Entry
	{
		uptr code; // 0: empty
		u32 hash_key, key0, key1;
		u32 length;
		u64 unused;
	};
	static_assert(sizeof(Entry) == 32);

	struct Table
	{
		static constexpr u32 COUNT = 1024;
		alignas(64) Entry entries[COUNT];

		void Clear() { std::memset(entries, 0, sizeof(entries)); }

		// The size costs no speed: each unpack uses one cache line of it, and with few in a large table they are rarely at the same place.
		__forceinline Entry& At(u32 hash_key, u32 key0, u32 key1)
		{
			return entries[(hash_key * 0x9e3779b1u + key1 * 0x85ebca77u + key0 * 0xc2b2ae3du) >> 22]; // the highest 10 bits
		}

		static __forceinline bool Is(const Entry& e, u32 hash_key, u32 key0, u32 key1)
		{
			return e.code != 0 && e.hash_key == hash_key && e.key0 == key0 && e.key1 == key1;
		}
	};
	inline Table s_tables[2]; // VIF0 on the EE thread, VIF1 on the VU1 thread (or the EE thread without MTVU)
} // namespace PS4VifLookup
