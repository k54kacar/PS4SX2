// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Atomic CPU-to-GS menu snapshot, independent of renderer headers.
#pragma once

#include <algorithm>
#include <cstdint>

namespace PS4GameMenu
{
	// Rows of the emulator pause panel (L1+R1+L3+R3), top to bottom.
	enum InGameRow : unsigned
	{
		RowResume = 0,
		RowResolution,
		RowAspect,
		RowOverlay,
		RowSaveState,
		RowLoadState,
		RowGameSettings,
		RowMainMenu,
		RowExit,
		RowCount
	};

	inline constexpr unsigned SaveStateSlots = 5; // slots 1..5

	struct InGameMenuState
	{
		bool visible;
		unsigned selected;
		unsigned upscale;
		unsigned max_upscale;
		unsigned aspect;
		bool show_overlay;
		unsigned save_slot = 1; // slot on the Save state row, 1..SaveStateSlots
		unsigned load_slot = 1; // slot on the Load state row (chosen separately)
	};

	constexpr std::uint32_t PackInGameMenuState(InGameMenuState value)
	{
		if (!value.visible)
			return 0;
		const unsigned limit = std::clamp(value.max_upscale, 1u, 4u);
		return (std::min(value.selected, RowCount - 1u) + 1u) |
			(std::clamp(value.upscale, 1u, limit) << 8) |
			(limit << 12) |
			(std::min(value.aspect, 4u) << 16) |
			(value.show_overlay ? (1u << 20) : 0u) |
			(std::clamp(value.save_slot, 1u, SaveStateSlots) << 21) |
			(std::clamp(value.load_slot, 1u, SaveStateSlots) << 24);
	}

	constexpr InGameMenuState UnpackInGameMenuState(std::uint32_t value)
	{
		// These fields occupy FOUR bits, not eight. Reading 0xff here mixed the
		// resolution with its limit (1 became 65), and aspect with overlay (0 became 16).
		const unsigned selection = value & 0xffu;
		const unsigned limit = std::clamp((value >> 12) & 0x0fu, 1u, 4u);
		return {selection != 0, selection ? std::min(selection - 1u, RowCount - 1u) : 0u,
			std::clamp((value >> 8) & 0x0fu, 1u, limit), limit,
			std::min((value >> 16) & 0x0fu, 4u), (value & (1u << 20)) != 0,
			std::clamp((value >> 21) & 0x07u, 1u, SaveStateSlots),
			std::clamp((value >> 24) & 0x07u, 1u, SaveStateSlots)};
	}
} // namespace PS4GameMenu
