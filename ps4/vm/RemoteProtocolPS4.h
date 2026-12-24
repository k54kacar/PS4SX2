// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) The remote test link without sockets or PS4 headers, so that it can be tested on a PC: the command
// lines a PC may send, and the queue that plays button presses.
#pragma once

#include <array>
#include <charconv>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>

namespace PS4RemoteProtocol
{
	// Same bits as the ORBIS_PAD_BUTTON_* constants (checked in RemoteControlPS4.cpp).
	struct ButtonName
	{
		std::string_view name;
		std::uint32_t mask;
	};
	inline constexpr std::array<ButtonName, 17> Buttons = {{{"l3", 0x0002}, {"r3", 0x0004}, {"options", 0x0008},
		{"up", 0x0010}, {"right", 0x0020}, {"down", 0x0040}, {"left", 0x0080}, {"l2", 0x0100}, {"r2", 0x0200},
		{"l1", 0x0400}, {"r1", 0x0800}, {"triangle", 0x1000}, {"circle", 0x2000}, {"cross", 0x4000},
		{"square", 0x8000}, {"touchpad", 0x100000}, {"none", 0}}};

	struct PadStep
	{
		std::uint32_t buttons = 0;
		std::uint8_t lx = 128, ly = 128, rx = 128, ry = 128; // sticks, 128 = centre
		std::uint32_t length = 0;
		bool frames = false; // length in PS2 frames instead of milliseconds
	};

	// Plays steps one after another. A step starts when it is first read, so each one is seen at least once however
	// slow the reader is; a small overshoot is taken off the next step, so that a long route keeps its total length.
	class PadPlayer
	{
	public:
		static constexpr std::size_t MaxSteps = 2048;

		bool Add(const PadStep& step)
		{
			if (m_steps.size() >= MaxSteps || step.length == 0)
				return false;
			m_steps.push_back(step);
			return true;
		}
		void Clear()
		{
			m_steps.clear();
			m_started = false;
		}
		std::size_t Size() const { return m_steps.size(); }

		// The step to hold now, or nullptr. frame_clock: the PS2 is running, so "frame" counts; otherwise a frame
		// lasts 20 ms (menus, paused game).
		const PadStep* Update(std::uint64_t now_ms, std::uint32_t frame, bool frame_clock)
		{
			if (m_steps.empty())
				return nullptr;
			if (!m_started)
			{
				Start(now_ms, frame);
				return &m_steps.front();
			}
			const PadStep& step = m_steps.front();
			const bool by_frame = step.frames && frame_clock;
			const std::uint64_t length = step.frames && !frame_clock ? step.length * std::uint64_t{20} : step.length;
			const std::uint64_t elapsed = by_frame ? static_cast<std::uint32_t>(frame - m_start_frame) : now_ms - m_start_ms;
			if (elapsed < length)
				return &step;
			const std::uint64_t late = elapsed - length;
			const bool frames = step.frames;
			m_steps.pop_front();
			m_started = false;
			if (m_steps.empty())
				return nullptr;
			Start(now_ms, frame);
			const PadStep& next = m_steps.front();
			if (next.frames == frames && late < next.length && late <= (by_frame ? 4u : 80u))
			{
				if (by_frame)
					m_start_frame = frame - static_cast<std::uint32_t>(late);
				else
					m_start_ms = now_ms - late;
			}
			return &next;
		}

	private:
		void Start(std::uint64_t now_ms, std::uint32_t frame)
		{
			m_started = true;
			m_start_ms = now_ms;
			m_start_frame = frame;
		}

		std::deque<PadStep> m_steps;
		std::uint64_t m_start_ms = 0;
		std::uint32_t m_start_frame = 0;
		bool m_started = false;
	};

	struct Command
	{
		enum class Kind
		{
			Invalid, // text = why
			Pad,     // pad cross+up 200ms [lx ly rx ry]   or 10f (PS2 frames)
			Clear,   // clear: releases everything
			Launch,  // launch <path>
			Load,    // load <1-5>
			Menu,    // menu: back to the main menu
			Shot,    // shot [jpg|png]
			Status,  // status
			Ping,    // ping: both sides see that the link still works
		};
		Kind kind = Kind::Invalid;
		PadStep pad;
		unsigned slot = 0;
		std::string text;
	};

	inline std::string_view NextWord(std::string_view& rest)
	{
		while (!rest.empty() && rest.front() == ' ')
			rest.remove_prefix(1);
		const std::size_t end = rest.find(' ');
		const std::string_view word = rest.substr(0, end);
		rest.remove_prefix(end == std::string_view::npos ? rest.size() : end);
		return word;
	}

	inline bool ReadNumber(std::string_view word, std::uint32_t max, std::uint32_t* value)
	{
		const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), *value);
		return error == std::errc{} && end == word.data() + word.size() && !word.empty() && *value <= max;
	}

	// Only places where the emulator itself looks for games.
	inline bool IsGamePath(std::string_view path)
	{
		if (path.size() < 8 || path.size() > 900 || path.find("..") != std::string_view::npos)
			return false;
		for (const char c : path)
		{
			if (static_cast<unsigned char>(c) < 0x20)
				return false;
		}
		return path.starts_with("/data/PS4SX2/") || path.starts_with("/mnt/usb") || path.starts_with("smb://");
	}

	inline Command Parse(std::string_view line)
	{
		Command command;
		const auto fail = [&command](const char* why) {
			command.kind = Command::Kind::Invalid;
			command.text = why;
			return command;
		};
		while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' '))
			line.remove_suffix(1);
		const std::string_view name = NextWord(line);
		if (name == "ping" || name == "status" || name == "clear" || name == "menu")
		{
			if (!NextWord(line).empty())
				return fail("this command takes no arguments");
			command.kind = name == "ping" ? Command::Kind::Ping : name == "status" ? Command::Kind::Status :
			               name == "clear" ? Command::Kind::Clear : Command::Kind::Menu;
			return command;
		}
		if (name == "pad")
		{
			std::string_view buttons = NextWord(line);
			if (buttons.empty())
				return fail("pad: which buttons? (none for only the sticks)");
			while (!buttons.empty())
			{
				const std::size_t plus = buttons.find('+');
				const std::string_view button = buttons.substr(0, plus);
				buttons.remove_prefix(plus == std::string_view::npos ? buttons.size() : plus + 1);
				bool known = false;
				for (const ButtonName& entry : Buttons)
				{
					if (entry.name == button)
					{
						command.pad.buttons |= entry.mask;
						known = true;
					}
				}
				if (!known)
					return fail("pad: unknown button");
			}
			std::string_view length = NextWord(line);
			if (length.ends_with("ms"))
				length.remove_suffix(2);
			else if (length.ends_with("f"))
			{
				length.remove_suffix(1);
				command.pad.frames = true;
			}
			else
				return fail("pad: length needs ms or f, such as 200ms or 10f");
			if (!ReadNumber(length, 600000, &command.pad.length) || command.pad.length == 0)
				return fail("pad: bad length");
			std::uint8_t* const sticks[] = {&command.pad.lx, &command.pad.ly, &command.pad.rx, &command.pad.ry};
			for (std::uint8_t* stick : sticks)
			{
				const std::string_view word = NextWord(line);
				if (word.empty())
					break;
				std::uint32_t value = 0;
				if (!ReadNumber(word, 255, &value))
					return fail("pad: sticks are 0 to 255");
				*stick = static_cast<std::uint8_t>(value);
			}
			if (!NextWord(line).empty())
				return fail("pad: too many values");
			command.kind = Command::Kind::Pad;
			return command;
		}
		if (name == "launch")
		{
			while (!line.empty() && line.front() == ' ')
				line.remove_prefix(1);
			if (!IsGamePath(line))
				return fail("launch: the path must be under /data/PS4SX2/, /mnt/usb or smb://");
			command.text = line;
			command.kind = Command::Kind::Launch;
			return command;
		}
		if (name == "load")
		{
			std::uint32_t slot = 0;
			if (!ReadNumber(NextWord(line), 5, &slot) || slot == 0 || !NextWord(line).empty())
				return fail("load: slot 1 to 5");
			command.slot = slot;
			command.kind = Command::Kind::Load;
			return command;
		}
		if (name == "shot")
		{
			const std::string_view format = NextWord(line);
			if ((!format.empty() && format != "jpg" && format != "png") || !NextWord(line).empty())
				return fail("shot: jpg or png");
			command.text = format.empty() ? "jpg" : format;
			command.kind = Command::Kind::Shot;
			return command;
		}
		return fail("unknown command");
	}
} // namespace PS4RemoteProtocol
