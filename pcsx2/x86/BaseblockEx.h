// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include <algorithm>
#include <cstring>
#include <map>
#include <vector>

#include "common/Assertions.h"

// Every potential jump point in the PS2's addressable memory has a BASEBLOCK
// associated with it. So that means a BASEBLOCK for every 4 bytes of PS2
// addressable memory.  Yay!
struct BASEBLOCK
{
	uptr m_pFnptr;

	__inline uptr GetFnptr() const { return m_pFnptr; }
	void __inline SetFnptr(uptr ptr) { m_pFnptr = ptr; }
};

// extra block info (only valid for start of fn)
struct BASEBLOCKEX
{
	uptr fnptr;
	u32 startpc;
	u32 size;    // The size in dwords (equivalent to the number of instructions)
	u32 x86size; // The size in byte of the translated x86 instructions

#ifdef PCSX2_DEVBUILD
	// Could be useful to instrument the block
	//u32 visited; // number of times called
	//u64 ltime; // regs it assumes to have set already
#endif
};

// (AI-assisted) All blocks, sorted by startpc, with the same numbering as upstream's one flat array
// (`array[i]` is the i-th block). Upstream moved half of that array for every new block; with the 40,000
// to 70,000 blocks of a large game that is 0.5 to 0.8 MB each, and a new area adds thousands of blocks
// within a second. Here the blocks live in small groups, so a new block moves at most one group.
//
// Like upstream: a pointer to a block is valid until the next insert or erase, and erase never
// allocates or frees (it can run inside the page fault handler).
class BaseBlockArray
{
	static constexpr s32 GroupSize = 256;

	struct Group
	{
		u32 startpc; // of its first block
		s32 first; // number of its first block
		s32 count; // never 0
		BASEBLOCKEX* blocks;
	};

	std::vector<Group> groups;
	std::vector<BASEBLOCKEX*> unused; // has room for every group, see allocate()
	s32 _Size = 0;
	size_t allocated = 0;

	BASEBLOCKEX* allocate()
	{
		if (!unused.empty())
		{
			BASEBLOCKEX* const blocks = unused.back();
			unused.pop_back();
			return blocks;
		}
		if (unused.capacity() <= allocated)
			unused.reserve(allocated * 2 + 64);
		allocated++;
		return new BASEBLOCKEX[GroupSize];
	}

	// The last group that starts at or before startpc, or the first group.
	__fi size_t groupOfAddress(u32 startpc) const
	{
		size_t imin = 0, imax = groups.size();
		while (imax - imin > 1)
		{
			const size_t imid = (imin + imax) >> 1;
			if (groups[imid].startpc > startpc)
				imax = imid;
			else
				imin = imid;
		}
		return imin;
	}

	__fi size_t groupOfIndex(s32 idx) const
	{
		size_t imin = 0, imax = groups.size();
		while (imax - imin > 1)
		{
			const size_t imid = (imin + imax) >> 1;
			if (groups[imid].first > idx)
				imax = imid;
			else
				imin = imid;
		}
		return imin;
	}

	// The number of blocks in this group that start at or before startpc.
	static __fi s32 countUpTo(const Group& group, u32 startpc)
	{
		s32 imin = 0, imax = group.count;
		while (imin < imax)
		{
			const s32 imid = (imin + imax) >> 1;
			if (group.blocks[imid].startpc > startpc)
				imax = imid;
			else
				imin = imid + 1;
		}
		return imin;
	}

public:
	BaseBlockArray() = default;
	BaseBlockArray(const BaseBlockArray&) = delete;
	BaseBlockArray& operator=(const BaseBlockArray&) = delete;

	~BaseBlockArray()
	{
		clear();
		for (BASEBLOCKEX* blocks : unused)
			delete[] blocks;
	}

	BASEBLOCKEX* insert(u32 startpc, uptr fnptr)
	{
		if (groups.empty())
			groups.push_back({startpc, 0, 0, allocate()});

		size_t at = groupOfAddress(startpc);
		if (groups[at].count == GroupSize)
		{
			// Full: its upper half becomes a new group.
			constexpr s32 half = GroupSize / 2;
			BASEBLOCKEX* const upper = allocate();
			memcpy(upper, groups[at].blocks + half, half * sizeof(BASEBLOCKEX));
			groups[at].count = half;
			groups.insert(groups.begin() + at + 1, {upper[0].startpc, groups[at].first + half, half, upper});
			if (upper[0].startpc <= startpc)
				at++;
		}

		Group& group = groups[at];
		const s32 imin = countUpTo(group, startpc);
		if (imin < group.count)
		{
			// make a hole for a new block.
			memmove(group.blocks + imin + 1, group.blocks + imin, (group.count - imin) * sizeof(BASEBLOCKEX));
		}

		BASEBLOCKEX* const block = group.blocks + imin;
		memset(block, 0, sizeof(BASEBLOCKEX));
		block->startpc = startpc;
		block->fnptr = fnptr;
		group.startpc = group.blocks[0].startpc;
		group.count++;
		for (size_t i = at + 1; i < groups.size(); i++)
			groups[i].first++;
		_Size++;
		return block;
	}

	__fi BASEBLOCKEX& operator[](int idx) const
	{
		const Group& group = groups[groupOfIndex(idx)];
		return group.blocks[idx - group.first];
	}

	// The last block that starts at or before startpc. 0 when all blocks start later, -1 without blocks.
	__fi int lastIndex(u32 startpc) const
	{
		if (groups.empty())
			return -1;
		const Group& group = groups[groupOfAddress(startpc)];
		return std::max(group.first + countUpTo(group, startpc) - 1, 0);
	}

	// Every block in order, without a search for each one.
	template <typename Function>
	__fi void forEach(const Function& function) const
	{
		for (const Group& group : groups)
		{
			for (s32 i = 0; i < group.count; i++)
				function(group.blocks[i]);
		}
	}

	void clear()
	{
		for (const Group& group : groups)
			unused.push_back(group.blocks);
		groups.clear();
		_Size = 0;
	}

	__fi u32 size() const
	{
		return _Size;
	}

	// Removes the blocks first up to and without last.
	void erase(s32 first, s32 last)
	{
		if (first >= last)
			return;

		size_t at = groupOfIndex(first), keep = at;
		_Size -= last - first;
		s32 number = groups[at].first;
		for (; at < groups.size(); at++)
		{
			Group group = groups[at];
			const s32 from = std::clamp(first - group.first, 0, group.count);
			const s32 to = std::clamp(last - group.first, 0, group.count);
			if (from < to)
			{
				memmove(group.blocks + from, group.blocks + to, (group.count - to) * sizeof(BASEBLOCKEX));
				group.count -= to - from;
			}
			if (group.count == 0)
			{
				unused.push_back(group.blocks);
				continue;
			}
			group.startpc = group.blocks[0].startpc;
			group.first = number;
			number += group.count;
			groups[keep++] = group;
		}
		groups.resize(keep);
	}
};

class BaseBlocks
{
protected:
	typedef std::multimap<u32, uptr>::iterator linkiter_t;

	// switch to a hash map later?
	std::multimap<u32, uptr> links;
	uptr recompiler;
	BaseBlockArray blocks;

public:
	BaseBlocks()
		: recompiler(0)
	{
	}

	void SetJITCompile(const void *recompiler_)
	{
		recompiler = reinterpret_cast<uptr>(recompiler_);
	}

	BASEBLOCKEX* New(u32 startpc, uptr fnptr);
	int LastIndex(u32 startpc) const;
	//BASEBLOCKEX* GetByX86(uptr ip);

	__fi int Index(u32 startpc) const
	{
		int idx = LastIndex(startpc);

		if ((idx == -1) || (startpc < blocks[idx].startpc) ||
			((blocks[idx].size) && (startpc >= blocks[idx].startpc + blocks[idx].size * 4)))
			return -1;
		else
			return idx;
	}

	__fi BASEBLOCKEX* operator[](int idx)
	{
		if (idx < 0 || idx >= (int)blocks.size())
			return 0;

		return &blocks[idx];
	}

	template <typename Function>
	__fi void ForEach(const Function& function) const
	{
		blocks.forEach(function);
	}

	__fi BASEBLOCKEX* Get(u32 startpc)
	{
		return (*this)[Index(startpc)];
	}

	__fi void Remove(int first, int last)
	{
		pxAssert(first <= last);
		int idx = first;
		do
		{
			pxAssert(idx <= last);

			//u32 startpc = blocks[idx].startpc;
			std::pair<linkiter_t, linkiter_t> range = links.equal_range(blocks[idx].startpc);
			for (linkiter_t i = range.first; i != range.second; ++i)
				*(u32*)i->second = recompiler - (i->second + 4);

			if (IsDevBuild)
			{
				// Clear the first instruction to 0xcc (breakpoint), as a way to assert if some
				// static jumps get left behind to this block.  Note: Do not clear more than the
				// first byte, since this code is called during exception handlers and event handlers
				// both of which expect to be able to return to the recompiled code.

				BASEBLOCKEX effu(blocks[idx]);
				memset((void*)effu.fnptr, 0xcc, 1);
			}
		} while (idx++ < last);

		// TODO: remove links from this block?
		blocks.erase(first, last + 1);
	}

	void Link(u32 pc, s32* jumpptr);

	__fi void Reset()
	{
		blocks.clear();
		links.clear();
	}
};

#define PC_GETBLOCK_(x, reclut) ((BASEBLOCK*)(reclut[((u32)(x)) >> 16] + (x) * (sizeof(BASEBLOCK) / 4)))

/**
 * Add a page to the recompiler lookup table
 *
 * Will associate `reclut[pagebase + pageidx]` with `mapbase[mappage << 14]`
 * Will associate `hwlut[pagebase + pageidx]` with `pageidx << 16`
 */
static inline void recLUT_SetPage(uptr reclut[0x10000], u32 hwlut[0x10000],
                                  BASEBLOCK* mapbase, uint pagebase, uint pageidx, uint mappage)
{
	// this value is in 64k pages!
	uint page = pagebase + pageidx;

	pxAssert(page < 0x10000);
	reclut[page] = (uptr)&mapbase[((s32)mappage - (s32)page) << 14];
	if (hwlut)
		hwlut[page] = 0u - (pagebase << 16);
}

static_assert(sizeof(BASEBLOCK) == 8, "BASEBLOCK is not 8 bytes");
