// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

// (AI-assisted) Shorter code for the calculations of a VU program. Every result stays exactly the same, to the last bit. (One thing was
// never fixed: when two NaNs are added or multiplied, the emitter lets the register numbers decide which of the two is the result.)
//
// Measured in a fight of God of War II (PKG-86, 11,296 samples of the VU1 thread, 69% of them in translated code): these four are
// about 7% of that thread. The first and the third also count for the EE's own VU0 calculations (COP2).
//
// min_max      MAX and MINI compare the bits as whole numbers, because the PS2 has no infinities or denormals: 12 instructions. Whole
//              numbers give the right order at once, except when both values are negative: 4 instructions. If the sign of one of the
//              two is known (VF00, or I from this block), 1 instruction.
// mem_base     The address of VU1's memory was a 10-byte constant in front of every load and store. Now a register (rbp) holds it all the
//              time, and an address from VI00 needs no calculation at all.
// copy_fold    A calculation that has to leave its source alone was a copy and a calculation. The CPU can do that in one
//              instruction, with a separate destination; see xCopyFold in common/emitter/simd.cpp.
// short_tests  IBEQ and IBNE with VI00: that is "is it zero", so the register can be stored as it is.
//
// Each has a switch: a file in /data/PS4SX2, read when the app starts (ps4/vm/main.cpp).

#include <atomic>
#include <cstdint>

namespace PS4VuCalc
{
	struct Parts
	{
		bool min_max; // off with vm-no-vu-min-max
		bool mem_base; // off with vm-no-vu-mem-base
		bool copy_fold; // off with vm-no-vu-copy-fold
		bool short_tests; // off with vm-no-vu-short-tests
	};
	inline Parts s_on{};
} // namespace PS4VuCalc
