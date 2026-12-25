// SPDX-License-Identifier: GPL-3.0-or-later
// (AI-assisted) What the PS4 build adds to the shaderc adapter (ShaderCompiler.cpp).
#pragma once

#include <cstdint>

namespace PS4ShaderCompiler
{
	// The first shader glslang compiles in a process also builds its tables of built-in functions: 536 ms on the PS4,
	// against about 18 ms for each shader after that. The game stood still that long at the first new shader of a session.
	// This does that work on a thread of its own, while the menu starts; a shader needed earlier waits for the rest of it.
	// Off with /data/PS4SX2/vm-no-shader-warm-up. Call it once, before the first shader.
	void WarmUp();

	// The shaders compiled since the last call (not the warm-up), for the log. Any thread.
	struct Times
	{
		std::uint32_t shaders = 0;
		double total_ms = 0.0, longest_ms = 0.0;
	};
	Times TakeTimes();
} // namespace PS4ShaderCompiler
