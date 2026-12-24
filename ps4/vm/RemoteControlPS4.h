// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Remote test link: a PC on the same network can press buttons, start a game, load a save state, go back
// to the main menu and take screenshots, only inside PS4SX2.
//
// Off unless /data/PS4SX2/remote.conf exists with
//   host=<IP of the PC>   port=19423   key=<at least 16 characters>
// The console opens the connection, so nothing listens on the PS4. The PC has to prove that it knows the key (the key
// itself is never sent). When the link drops, all buttons are released.
#pragma once

#include <orbis/Pad.h>

#include <cstdint>
#include <string>
#include <vector>

namespace PS4Remote
{
	enum class State
	{
		Starting,
		Menu,
		Loading,
		Game,
		Paused,
		Closing,
	};

	struct Action
	{
		enum class Kind
		{
			None,
			LoadState,
			MainMenu,
		};
		Kind kind = Kind::None;
		unsigned slot = 0;
	};

	// Main thread, after the affinity mask is set. False when the link is off.
	bool Start();
	void Stop();

	// CPU thread. As scePadReadState, plus the buttons a PC holds. Works without a controller (pad < 0) while a PC is
	// connected. frame_clock: the PS2 runs, so steps given in frames follow "frame".
	int ReadPad(int pad, OrbisPadData* data, std::uint32_t frame = 0, bool frame_clock = false);

	// CPU thread: what the emulator is doing, for "status" and to refuse commands that do not fit.
	void SetState(State state);
	void SetGame(const std::string& path);
	void SetGameStarted(bool started);

	// Menu loop: a game the PC wants to start. Answer with Reply.
	bool TakeLaunch(std::string* path);
	// VMHostPoll: the action stays pending until FinishAction.
	Action PendingAction();
	void FinishAction();

	// CPU thread: true once per requested screenshot; then DeliverShot (any thread, RGBA pixels, empty = failed).
	bool TakeShotRequest();
	void DeliverShot(std::vector<std::uint32_t> pixels, std::uint32_t width, std::uint32_t height);

	// Any thread: one line to the PC ("ok ..." or "error ...").
	void Reply(const char* format, ...) __attribute__((format(printf, 1, 2)));
} // namespace PS4Remote
