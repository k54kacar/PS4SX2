// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Remote test link (see RemoteControlPS4.h). One thread on the helper cores owns the socket; the CPU
// thread only reads the button queue and picks up requests, so the emulator never waits for the network.
#include "RemoteControlPS4.h"
#include "RemoteProtocolPS4.h"

#include "common/Image.h"
#include "common/MD5Digest.h"

#include <orbis/Net.h>
#include <orbis/NetCtl.h>
#include <orbis/Sysmodule.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <optional>
#include <utility>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>

extern void ProbeLog(const char* format, ...);

namespace
{
	using PS4Remote::Action;
	using PS4Remote::State;
	using PS4RemoteProtocol::Command;
	using PS4RemoteProtocol::PadStep;

	constexpr const char* ConfigPath = "/data/PS4SX2/remote.conf";
	constexpr std::size_t MinimumKey = 16;
	constexpr std::size_t MaximumLine = 1024;
	constexpr std::uint64_t SilenceLimitMs = 20000; // the PC pings every 5 s

	static_assert(ORBIS_PAD_BUTTON_L3 == 0x0002 && ORBIS_PAD_BUTTON_R3 == 0x0004 && ORBIS_PAD_BUTTON_OPTIONS == 0x0008 &&
	              ORBIS_PAD_BUTTON_UP == 0x0010 && ORBIS_PAD_BUTTON_RIGHT == 0x0020 && ORBIS_PAD_BUTTON_DOWN == 0x0040 &&
	              ORBIS_PAD_BUTTON_LEFT == 0x0080 && ORBIS_PAD_BUTTON_L2 == 0x0100 && ORBIS_PAD_BUTTON_R2 == 0x0200 &&
	              ORBIS_PAD_BUTTON_L1 == 0x0400 && ORBIS_PAD_BUTTON_R1 == 0x0800 && ORBIS_PAD_BUTTON_TRIANGLE == 0x1000 &&
	              ORBIS_PAD_BUTTON_CIRCLE == 0x2000 && ORBIS_PAD_BUTTON_CROSS == 0x4000 && ORBIS_PAD_BUTTON_SQUARE == 0x8000 &&
	              ORBIS_PAD_BUTTON_TOUCH_PAD == 0x100000,
		"RemoteProtocolPS4.h has its own copy of the button bits");

	std::string s_host, s_key;
	int s_port = 19423;

	pthread_t s_thread{};
	bool s_running = false;
	std::atomic<bool> s_stopping{false};
	std::atomic<bool> s_connected{false}; // the PC has proved the key

	// Everything below is shared with the CPU thread.
	pthread_mutex_t s_mutex = PTHREAD_MUTEX_INITIALIZER;
	class Lock
	{
	public:
		Lock() { pthread_mutex_lock(&s_mutex); }
		~Lock() { pthread_mutex_unlock(&s_mutex); }
		Lock(const Lock&) = delete;
		Lock& operator=(const Lock&) = delete;
	};
	PS4RemoteProtocol::PadPlayer s_player;
	std::deque<std::string> s_outbox;
	std::string s_game, s_launch, s_shot_format;
	Action s_action;
	std::vector<std::uint32_t> s_shot_pixels;
	std::uint32_t s_shot_width = 0, s_shot_height = 0;
	bool s_shot_busy = false, s_shot_ready = false;

	std::atomic<bool> s_playing{false}, s_action_pending{false}, s_launch_pending{false}, s_shot_requested{false};
	std::atomic<State> s_state{State::Starting};
	std::atomic<bool> s_game_started{false};
	std::atomic<std::uint32_t> s_frame{0};

	const char* StateName(State state)
	{
		switch (state)
		{
			case State::Menu: return "menu";
			case State::Loading: return "loading";
			case State::Game: return "game";
			case State::Paused: return "paused";
			case State::Closing: return "closing";
			default: return "starting";
		}
	}

	std::uint64_t NowMs()
	{
		struct timespec now{};
		clock_gettime(CLOCK_MONOTONIC, &now);
		return static_cast<std::uint64_t>(now.tv_sec) * 1000 + static_cast<std::uint64_t>(now.tv_nsec) / 1000000;
	}

	void SleepUnlessStopping(unsigned ms)
	{
		for (unsigned slept = 0; slept < ms && !s_stopping.load(std::memory_order_relaxed); slept += 50)
			usleep(50000);
	}

	std::string Md5Hex(const std::string& text)
	{
		MD5Digest digest;
		digest.Update(text.data(), static_cast<u32>(text.size()));
		u8 bytes[16];
		digest.Final(bytes);
		char hex[33];
		for (int i = 0; i < 16; i++)
			std::snprintf(hex + i * 2, 3, "%02x", bytes[i]);
		return hex;
	}

	// A new value for every connection, so that an answer seen on the network is useless later.
	std::string MakeNonce()
	{
		static unsigned s_count = 0;
		struct timespec real{}, mono{};
		clock_gettime(CLOCK_REALTIME, &real);
		clock_gettime(CLOCK_MONOTONIC, &mono);
		char seed[160];
		std::snprintf(seed, sizeof(seed), "%lld.%ld %lld.%ld %u %p", static_cast<long long>(real.tv_sec), real.tv_nsec,
			static_cast<long long>(mono.tv_sec), mono.tv_nsec, ++s_count, static_cast<void*>(&real));
		return Md5Hex(s_key + seed);
	}

	bool LoadConfig()
	{
		FILE* file = std::fopen(ConfigPath, "r");
		if (!file)
			return false;
		char line[256];
		while (std::fgets(line, sizeof(line), file))
		{
			std::string text(line);
			while (!text.empty() && std::strchr("\r\n \t", text.back()))
				text.pop_back();
			if (text.starts_with("host="))
				s_host = text.substr(5);
			else if (text.starts_with("port="))
				s_port = std::atoi(text.c_str() + 5);
			else if (text.starts_with("key="))
				s_key = text.substr(4);
		}
		std::fclose(file);
		return true;
	}

	int Connect()
	{
		const int sock = socket(AF_INET, SOCK_STREAM, 0);
		if (sock < 0)
			return -1;
		// Stays non-blocking: every wait below goes through poll and notices a stop request.
		fcntl(sock, F_SETFL, fcntl(sock, F_GETFL, 0) | O_NONBLOCK);
		struct sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_port = htons(static_cast<std::uint16_t>(s_port));
		if (inet_pton(AF_INET, s_host.c_str(), &address.sin_addr) == 1)
		{
			const int result = connect(sock, reinterpret_cast<struct sockaddr*>(&address), sizeof(address));
			if (result == 0 || errno == EINPROGRESS)
			{
				for (int i = 0; i < 20 && !s_stopping.load(std::memory_order_relaxed); i++)
				{
					struct pollfd wait{};
					wait.fd = sock;
					wait.events = POLLOUT;
					if (poll(&wait, 1, 100) <= 0)
						continue;
					int error = 0;
					socklen_t size = sizeof(error);
					getsockopt(sock, SOL_SOCKET, SO_ERROR, &error, &size);
					if (error != 0)
						break;
					int one = 1;
					setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
					return sock;
				}
			}
		}
		close(sock);
		return -1;
	}

	bool SendAll(int sock, const void* data, std::size_t size)
	{
		const char* bytes = static_cast<const char*>(data);
		std::uint64_t last_progress = NowMs();
		while (size > 0)
		{
			const ssize_t sent = send(sock, bytes, size, MSG_NOSIGNAL);
			if (sent > 0)
			{
				bytes += sent;
				size -= static_cast<std::size_t>(sent);
				last_progress = NowMs();
				continue;
			}
			if (sent < 0 && errno == EINTR)
				continue;
			if ((sent < 0 && errno != EAGAIN && errno != EWOULDBLOCK) || NowMs() - last_progress > 5000 ||
				s_stopping.load(std::memory_order_relaxed))
				return false;
			struct pollfd wait{};
			wait.fd = sock;
			wait.events = POLLOUT;
			poll(&wait, 1, 100);
		}
		return true;
	}

	// The link is gone (or starts): nothing may stay pressed or pending.
	void ReleaseAll()
	{
		const Lock lock;
		s_player.Clear();
		s_outbox.clear();
		s_launch.clear();
		s_action = {};
		s_shot_pixels = {};
		s_shot_ready = false;
		s_playing.store(false, std::memory_order_release);
		s_launch_pending.store(false, std::memory_order_release);
		s_action_pending.store(false, std::memory_order_release);
		s_shot_requested.store(false, std::memory_order_release);
		s_shot_busy = false;
	}

	void Execute(const Command& command)
	{
		const State state = s_state.load(std::memory_order_acquire);
		const bool in_game = state == State::Game || state == State::Paused;
		switch (command.kind)
		{
			case Command::Kind::Ping:
				PS4Remote::Reply("ok ping");
				return;
			case Command::Kind::Invalid:
				PS4Remote::Reply("error %s", command.text.c_str());
				return;
			case Command::Kind::Pad:
			{
				bool added;
				{
					const Lock lock;
					added = s_player.Add(command.pad);
					s_playing.store(s_player.Size() != 0, std::memory_order_release);
				}
				// No "ok" per step: a route has hundreds. "status" shows how many are left.
				if (!added)
					PS4Remote::Reply("error pad: the queue is full");
				return;
			}
			case Command::Kind::Clear:
			{
				{
					const Lock lock;
					s_player.Clear();
					s_playing.store(false, std::memory_order_release);
				}
				PS4Remote::Reply("ok clear");
				return;
			}
			case Command::Kind::Launch:
			{
				if (state != State::Menu)
				{
					PS4Remote::Reply("error launch: only from the main menu (now: %s)", StateName(state));
					return;
				}
				ProbeLog("Remote: launch %s\n", command.text.c_str());
				const Lock lock;
				s_launch = command.text;
				s_launch_pending.store(true, std::memory_order_release);
				return;
			}
			case Command::Kind::Load:
			case Command::Kind::Menu:
			{
				const bool load = command.kind == Command::Kind::Load;
				if (!in_game || (load && !s_game_started.load(std::memory_order_acquire)))
				{
					PS4Remote::Reply("error %s: %s", load ? "load" : "menu",
						in_game ? "the game has not started yet" : "no game is running");
					return;
				}
				ProbeLog("Remote: %s\n", load ? "load state" : "main menu");
				const Lock lock;
				s_player.Clear(); // a route never continues across a loaded state or the menu
				s_playing.store(false, std::memory_order_release);
				s_action = {load ? Action::Kind::LoadState : Action::Kind::MainMenu, command.slot};
				s_action_pending.store(true, std::memory_order_release);
				return;
			}
			case Command::Kind::Shot:
			{
				bool busy;
				{
					const Lock lock;
					busy = s_shot_busy;
					s_shot_busy = true;
					if (!busy)
						s_shot_format = command.text;
				}
				if (busy)
					PS4Remote::Reply("error shot: the previous one is not finished");
				else
					s_shot_requested.store(true, std::memory_order_release);
				return;
			}
			case Command::Kind::Status:
			{
				std::string game;
				std::size_t steps;
				{
					const Lock lock;
					game = s_game;
					steps = s_player.Size();
				}
				PS4Remote::Reply("ok status state=%s started=%d frame=%u steps=%zu game=%s", StateName(state),
					s_game_started.load(std::memory_order_acquire) ? 1 : 0, s_frame.load(std::memory_order_relaxed), steps,
					game.c_str());
				return;
			}
		}
	}

	bool SendShot(int sock)
	{
		std::vector<std::uint32_t> pixels;
		std::uint32_t width, height;
		std::string format;
		{
			const Lock lock;
			if (!s_shot_ready)
				return true;
			pixels.swap(s_shot_pixels);
			width = s_shot_width;
			height = s_shot_height;
			format = s_shot_format;
			s_shot_ready = false;
		}
		std::optional<std::vector<u8>> file;
		if (!pixels.empty())
		{
			for (std::uint32_t& pixel : pixels)
				pixel |= 0xff000000u; // the screen ignores alpha
			const RGBA8Image image(width, height, std::move(pixels));
			file = image.SaveToBuffer(format == "png" ? "shot.png" : "shot.jpg", format == "png" ? 50 : 92);
		}
		{
			const Lock lock;
			s_shot_busy = false;
		}
		if (!file || file->empty())
			return SendAll(sock, "error shot: no picture\n", 23);
		char header[96];
		const int length = std::snprintf(header, sizeof(header), "shot %s %u %u %zu\n", format.c_str(), width, height, file->size());
		return SendAll(sock, header, static_cast<std::size_t>(length)) && SendAll(sock, file->data(), file->size());
	}

	void Session(int sock)
	{
		const std::string nonce = MakeNonce();
		const std::string expected = "auth " + Md5Hex(s_key + ":" + nonce);
		const std::string hello = "hello PS4SX2-remote 1 " + nonce + "\n";
		if (!SendAll(sock, hello.data(), hello.size()))
			return;
		std::string input;
		bool trusted = false;
		std::uint64_t last_heard = NowMs();
		while (!s_stopping.load(std::memory_order_relaxed))
		{
			struct pollfd wait{};
			wait.fd = sock;
			wait.events = POLLIN;
			if (poll(&wait, 1, 50) > 0)
			{
				char buffer[2048];
				const ssize_t got = recv(sock, buffer, sizeof(buffer), 0);
				if (got == 0 || (got < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK))
					break;
				if (got > 0)
				{
					input.append(buffer, static_cast<std::size_t>(got));
					last_heard = NowMs();
				}
			}
			if (NowMs() - last_heard > (trusted ? SilenceLimitMs : 5000))
			{
				ProbeLog("Remote: the PC is silent, disconnecting\n");
				break;
			}
			std::size_t start = 0;
			for (std::size_t end; (end = input.find('\n', start)) != std::string::npos; start = end + 1)
			{
				const std::string_view line = std::string_view(input).substr(start, end - start);
				if (trusted)
					Execute(PS4RemoteProtocol::Parse(line));
				else if (line == expected)
				{
					trusted = true;
					s_connected.store(true, std::memory_order_release);
					ProbeLog("Remote: a PC with the right key is connected\n");
					PS4Remote::Reply("ok auth");
				}
				else
				{
					ProbeLog("Remote: refused, wrong key\n");
					return;
				}
			}
			input.erase(0, start);
			if (input.size() > MaximumLine)
				break;
			std::deque<std::string> lines;
			{
				const Lock lock;
				lines.swap(s_outbox);
			}
			for (const std::string& line : lines)
			{
				if (!SendAll(sock, line.data(), line.size()))
					return;
			}
			if (trusted && !SendShot(sock))
				return;
		}
	}

	void* ThreadMain(void*)
	{
		pthread_setname_np(pthread_self(), "PS4 remote");
		sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET);
		sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NETCTL);
		sceNetInit(); // an error here means that it was already done (as in TelemetryPS4.cpp)
		sceNetCtlInit();
		while (!s_stopping.load(std::memory_order_relaxed))
		{
			const int sock = Connect();
			if (sock >= 0)
			{
				Session(sock);
				s_connected.store(false, std::memory_order_release);
				shutdown(sock, SHUT_RDWR);
				close(sock);
				ReleaseAll();
			}
			SleepUnlessStopping(sock >= 0 ? 1000 : 3000);
		}
		return nullptr;
	}
} // namespace

namespace PS4Remote
{
	bool Start()
	{
		if (!LoadConfig())
			return false; // the normal case: no file, no thread
		if (s_host.empty() || s_port <= 0 || s_port > 65535 || s_key.size() < MinimumKey)
		{
			ProbeLog("Remote: off, %s needs host=, port= and a key= of at least %zu characters\n", ConfigPath, MinimumKey);
			return false;
		}
		s_stopping.store(false, std::memory_order_relaxed);
		pthread_attr_t attributes;
		int result = pthread_attr_init(&attributes);
		if (result == 0)
		{
			result = pthread_attr_setstacksize(&attributes, 512 * 1024); // the JPEG and PNG writers run here
			if (result == 0)
				result = pthread_create(&s_thread, &attributes, ThreadMain, nullptr);
			pthread_attr_destroy(&attributes);
		}
		s_running = result == 0;
		ProbeLog("Remote: test link %s (%s:%d, error=%d)\n", s_running ? "on" : "failed", s_host.c_str(), s_port, result);
		return s_running;
	}

	void Stop()
	{
		if (!s_running)
			return;
		s_stopping.store(true, std::memory_order_relaxed);
		pthread_join(s_thread, nullptr);
		s_running = false;
	}

	int ReadPad(int pad, OrbisPadData* data, std::uint32_t frame, bool frame_clock)
	{
		const int result = pad >= 0 ? scePadReadState(pad, data) : -1;
		if (!s_connected.load(std::memory_order_acquire))
			return result;
		if (frame_clock)
			s_frame.store(frame, std::memory_order_relaxed);
		if (result != 0 || !data->connected)
		{
			// The PC replaces a controller that is off.
			*data = {};
			data->leftStick.x = data->leftStick.y = data->rightStick.x = data->rightStick.y = 128;
			data->connected = 1;
		}
		if (!s_playing.load(std::memory_order_acquire))
			return 0;
		const Lock lock;
		const PadStep* const step = s_player.Update(NowMs(), frame, frame_clock);
		if (!step)
		{
			s_playing.store(false, std::memory_order_release);
			return 0;
		}
		data->buttons |= step->buttons;
		if (step->lx != 128 || step->ly != 128)
		{
			data->leftStick.x = step->lx;
			data->leftStick.y = step->ly;
		}
		if (step->rx != 128 || step->ry != 128)
		{
			data->rightStick.x = step->rx;
			data->rightStick.y = step->ry;
		}
		if (step->buttons & ORBIS_PAD_BUTTON_L2)
			data->analogButtons.l2 = 255;
		if (step->buttons & ORBIS_PAD_BUTTON_R2)
			data->analogButtons.r2 = 255;
		return 0;
	}

	void SetState(State state) { s_state.store(state, std::memory_order_release); }
	void SetGameStarted(bool started) { s_game_started.store(started, std::memory_order_release); }

	void SetGame(const std::string& path)
	{
		const Lock lock;
		s_game = path;
	}

	bool TakeLaunch(std::string* path)
	{
		if (!s_launch_pending.load(std::memory_order_acquire))
			return false;
		const Lock lock;
		*path = std::exchange(s_launch, {});
		s_launch_pending.store(false, std::memory_order_release);
		return !path->empty();
	}

	Action PendingAction()
	{
		if (!s_action_pending.load(std::memory_order_acquire))
			return {};
		const Lock lock;
		return s_action;
	}

	void FinishAction()
	{
		const Lock lock;
		s_action = {};
		s_action_pending.store(false, std::memory_order_release);
	}

	bool TakeShotRequest()
	{
		return s_shot_requested.load(std::memory_order_relaxed) && s_shot_requested.exchange(false, std::memory_order_acq_rel);
	}

	void DeliverShot(std::vector<std::uint32_t> pixels, std::uint32_t width, std::uint32_t height)
	{
		const Lock lock;
		if (!s_shot_busy)
			return; // the PC left in the meantime
		s_shot_pixels = std::move(pixels);
		s_shot_width = width;
		s_shot_height = height;
		s_shot_ready = true;
	}

	void Reply(const char* format, ...)
	{
		if (!s_connected.load(std::memory_order_acquire))
			return;
		char text[MaximumLine + 256];
		va_list arguments;
		va_start(arguments, format);
		std::vsnprintf(text, sizeof(text) - 1, format, arguments);
		va_end(arguments);
		std::string line(text);
		std::replace(line.begin(), line.end(), '\n', ' ');
		line += '\n';
		const Lock lock;
		if (s_outbox.size() < 256)
			s_outbox.push_back(std::move(line));
	}
} // namespace PS4Remote
