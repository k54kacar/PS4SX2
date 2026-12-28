// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Boot the full PCSX2 VM on PS4, bypassing the incremental probe methodology.
#include "Config.h"
#include "PhysicalDisc.h"
#include "VMManager.h"
#include "Host.h"
#include "MTGS.h"
#include "OrbisEEProf.h"
#include "GS/GS.h"
#include "GS/Renderers/Vulkan/GSDeviceVK.h"
#include "GS/Renderers/Vulkan/VKShaderCache.h"
#include "common/Console.h"
#include "common/Threading.h"
#include "common/HostSys.h"
#include "common/Error.h"
#include "common/FileSystem.h"
#include "Memory.h"
#include "common/MemorySettingsInterface.h"
#include "common/Timer.h"
#include "ps2/BiosTools.h"
#include "R5900.h"
#include "R3000A.h"
#include "IPU/IPU.h"
#include "IPU/IPU_MultiISA.h"
#include "SIO/Pad/Pad.h"
#include "SIO/Pad/PadBase.h"
#include "SIO/Pad/PadDualshock2.h"
#include <sys/stat.h>
#include "CDVD/CDVD.h"
#include "ps4/core/VulkanVideoOut.h"
#include "ps4/core/ThreadCPUMetricsPS4.h"
#include "ps4/core/ThreadAffinityPS4.h"
#include "ps4/core/AudioStreamPS4.h"
#include "ps4/core/ProbeLoggerPS4.h"
#include "ps4/core/TelemetryPS4.h"
#include "ps4/core/LateReadBackPS4.h"
#include "ps4/core/GSClearPS4.h"
#include "ps4/core/GSPagesPS4.h"
#include "ps4/core/KickCopyPS4.h"
#include "ps4/core/MacroFlagsPS4.h"
#include "ps4/core/StripKickPS4.h"
#include "ps4/core/UnpackAheadPS4.h"
#include "ps4/core/VifLookupPS4.h"
#include "ps4/core/VuBlocksPS4.h"
#include "ps4/core/VuCalcPS4.h"
#include "ps4/core/VuFlagUsePS4.h"
#include "ps4/core/WaitSkipPS4.h"
#include "ps4/core/CPUSamplerPS4.h"
#include "PlayTunedPS4.h"
#include "RemoteControlPS4.h"
#include "Counters.h"
#include "MTVU.h"
#include "InGameMenuState.h"
#include "SaveStateSlotsPS4.h"
#include "StatePicturePS4.h"
#include "ps4/core/FileInMemoryPS4.h"
#include "fmt/format.h"
#include <ctime>
#include "ps4/core/IPUProfilePS4.h"
#include "ps4/core/EEEventProfilePS4.h"
#include "ps4/core/IOPProfilePS4.h"
#include "ps4/core/RecTimesPS4.h"
#include "ps4/compat/ShaderCompiler.h"
#include "ps4/core/SoundThreadPS4.h"
#include "ps4/core/EEHotspotsPS4.h"
#include "ps4/core/GSProfilePS4.h"
#include "HostPollGate.h"
#include "GameMenu.h"
#include "MenuThemes.h"
#include "SettingsPS4.h"
#include "Achievements.h"
#include "INISettingsInterface.h"
#include "common/Error.h"
#include "SessionLogs.h"
#include "ps4/core/WorkerProfilePS4.h"

#include <orbis/Pad.h>
#include <orbis/Sysmodule.h>
#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <orbis/VideoOut.h>
#include <orbis/libkernel.h>
#include <array>
#include <string>
#include <string_view>
#include <cstdio>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#include <atomic>
#include <algorithm>
#include <cctype>
#include <utility>
#include <cmath>
#include <dirent.h>
#include <vector>

static int s_log = -1;

#if defined(PCSX2_PS4_VM_BOOT_JIT)
extern void PS4TakeReturnCounts(u32* misses, u32* forgotten); // pcsx2/x86/ix86-32/iR5900.cpp
extern std::atomic<u32> g_orbis_rec_compiles, g_orbis_rec_discards, g_orbis_rec_page_resets, g_orbis_rec_full_resets, g_orbis_rec_faults;
extern bool g_ps4_vtlb_register_cache;
extern bool g_ps4_vtlb_bulk_register_cache;
extern bool g_ps4_skip_smc_checks;
extern bool g_ps4_page_smc;
extern bool g_orbis_vtlb_pushpop; // pcsx2/x86/ix86-32/recVTLB.cpp
extern bool g_ps4_gs_clear_pixels; // GSRendererHW.cpp (AI-assisted): Settings > EXPERIMENTAL > Fast GS memory clears off
extern bool g_ps4_spu2_fast; // spu2sys.cpp (AI-assisted): Settings > EXPERIMENTAL > Fast audio
extern bool newVifDynaRec; // Vif_Unpack.cpp (AI-assisted): Settings > EXPERIMENTAL > VIF dynarec
#endif
extern bool g_ps4_gs_tuning; // pcsx2/VMManager.cpp
extern std::atomic<int> g_orbis_vif_fast; // PlatformVM.cpp
extern std::atomic<int> g_orbis_pfw; // OrbisCompatPS4.cpp
extern std::atomic<u32> g_orbis_mtvu_ring_kb; // MTVU.cpp
#if defined(PCSX2_PS4_VM_BOOT_JIT)
extern bool g_ps4_bytecopy_fusion;
extern std::atomic<int> g_orbis_waitloop_ext;
extern std::atomic<u64> g_orbis_ee_evtests; // R5900.cpp
void OrbisEEStats(u64 out[8]); // pcsx2/MTVU.cpp
extern u64 g_ps4_vtlb_cached_quad_reads, g_ps4_vtlb_cached_writes;
extern u64 g_ps4_multiblock_wait_blocks, g_ps4_multiblock_wait_runs, g_ps4_multiblock_wait_iterations;
extern u64 g_ps4_bytecopy_blocks, g_ps4_bytecopy_runs, g_ps4_bytecopy_bytes;
extern u64 g_ps4_bytecopy_short, g_ps4_bytecopy_deadline, g_ps4_bytecopy_mapping, g_ps4_bytecopy_state, g_ps4_bytecopy_scratch;
extern u32 g_ps4_bytecopy_last_source, g_ps4_bytecopy_last_destination;
#endif

void ProbeLog(const char* format, ...)
{
	char text[4096];
	va_list args;
	va_start(args, format);
	const int length = std::vsnprintf(text, sizeof(text), format, args);
	va_end(args);
	if (length <= 0)
		return;
	const auto bytes = std::min(static_cast<std::size_t>(length), sizeof(text) - 1);
	PS4ProbeLogger::Write(text, bytes);
}

static int MigrateLegacyLogs()
{
	static constexpr const char* names[] = {
		"PCSX2-vm-boot.log", "PCSX2-vm-stdout.log", "PCSX2-vm-stderr.log",
		"emulog.txt", "xmb-trace.log", "crash.log"};
	int migrated = 0;
	mkdir("/data/PS4SX2/logs", 0777);
	for (const char* name : names)
	{
		char old_path[128];
		char new_path[128];
		snprintf(old_path, sizeof(old_path), "/data/PS4SX2/%s", name);
		snprintf(new_path, sizeof(new_path), "/data/PS4SX2/logs/%s", name);
		if (access(old_path, F_OK) != 0)
			continue;
		if (access(new_path, F_OK) == 0)
			snprintf(new_path, sizeof(new_path), "/data/PS4SX2/logs/legacy-%s", name);
		if (rename(old_path, new_path) == 0)
		{
			migrated++;
			if (s_log >= 0)
				ProbeLog("Log migration: %s -> %s\n", old_path, new_path);
		}
	}
	return migrated;
}

static void ConsoleMessage(LOGLEVEL level, ConsoleColors, std::string_view message)
{
	// (AI-assisted) Preserve errors and lifecycle logs; omit successful shader plumbing.
	if (level > LOGLEVEL_WARNING &&
		(message.starts_with("PS4 shaderc:") || message.starts_with("PS4 shader cache:") ||
			message.starts_with("PS4 Vulkan shader module:")))
		return;
	ProbeLog("%.*s\n", static_cast<int>(message.size()), message.data());
}

// (AI-assisted) All control callbacks execute on the CPU thread, including interpreter polling.
extern void VMHostSetCPUThread();
extern void VMHostDrainCPUQueue();
extern u64 VMHostGetCPUQueueLockCount();
static int s_pad = -1;
static std::string s_selected_game;
static bool s_use_vulkan_selector = false;
static u32 s_previous_pad_buttons = 0;
static u32 s_previous_host_buttons = 0;
static u32 s_blocked_pad_buttons = 0;
static bool s_menu_chord_latched = false;
static bool s_game_menu_open = false;
static unsigned s_game_menu_selection = 0;
static unsigned s_game_upscale = 1;
static unsigned s_max_game_upscale = 1;
static unsigned s_game_aspect = 1;
static bool s_game_show_performance_overlay = true;
static u32 s_game_menu_direction = 0;
static double s_game_menu_next_repeat = 0.0;
static std::atomic<bool> s_return_to_main_menu{false};
static Common::Timer s_run_timer;
static double s_last_log = -5.0;
static double s_last_input = -1.0;
static double s_last_pause_log = -5.0;
static u32 s_last_ee_cycle = 0;
static u64 s_host_poll_calls = 0;
static u64 s_last_host_poll_calls = 0;
static HostPollGate s_host_poll_gate;
static u64 s_host_clock_checks = 0;
static u64 s_last_host_clock_checks = 0;
static bool s_verbose_diag = false;

// (AI-assisted) Convert the DS4's 0..255 axis to DS2's range and absorb stick-center noise.
static u8 MapStickAxis(u8 value)
{
	constexpr int center = 128;
	constexpr int deadzone = 8;
	const int delta = static_cast<int>(value) - center;
	if (std::abs(delta) <= deadzone)
		return Pad::ANALOG_NEUTRAL_POSITION;
	if (delta < 0)
		return static_cast<u8>(center - 1 - ((-delta - deadzone) * 127 / (center - deadzone)));
	return static_cast<u8>(center - 1 + ((delta - deadzone) * 128 / (127 - deadzone)));
}

// (AI-assisted) Forward the PS4 controller to the first emulated DualShock 2.
static void VMHostUpdateController(const OrbisPadData& data)
{
	struct ButtonMapping
	{
		u32 host_mask;
		u32 ps2_button;
	};
	static constexpr ButtonMapping mappings[] = {
		{ORBIS_PAD_BUTTON_UP, PadDualshock2::Inputs::PAD_UP},
		{ORBIS_PAD_BUTTON_RIGHT, PadDualshock2::Inputs::PAD_RIGHT},
		{ORBIS_PAD_BUTTON_DOWN, PadDualshock2::Inputs::PAD_DOWN},
		{ORBIS_PAD_BUTTON_LEFT, PadDualshock2::Inputs::PAD_LEFT},
		{ORBIS_PAD_BUTTON_TRIANGLE, PadDualshock2::Inputs::PAD_TRIANGLE},
		{ORBIS_PAD_BUTTON_CIRCLE, PadDualshock2::Inputs::PAD_CIRCLE},
		{ORBIS_PAD_BUTTON_CROSS, PadDualshock2::Inputs::PAD_CROSS},
		{ORBIS_PAD_BUTTON_SQUARE, PadDualshock2::Inputs::PAD_SQUARE},
		{ORBIS_PAD_BUTTON_L1, PadDualshock2::Inputs::PAD_L1},
		{ORBIS_PAD_BUTTON_R1, PadDualshock2::Inputs::PAD_R1},
		{ORBIS_PAD_BUTTON_L3, PadDualshock2::Inputs::PAD_L3},
		{ORBIS_PAD_BUTTON_R3, PadDualshock2::Inputs::PAD_R3},
		{ORBIS_PAD_BUTTON_OPTIONS, PadDualshock2::Inputs::PAD_START},
		{ORBIS_PAD_BUTTON_TOUCH_PAD, PadDualshock2::Inputs::PAD_SELECT},
	};
	for (const ButtonMapping& mapping : mappings)
	{
		const bool was_pressed = (s_previous_pad_buttons & mapping.host_mask) != 0;
		const bool is_pressed = (data.buttons & mapping.host_mask) != 0;
		if (was_pressed != is_pressed)
			Pad::SetControllerState(0, mapping.ps2_button, is_pressed ? 1.0f : 0.0f);
	}
	s_previous_pad_buttons = data.buttons;

	if (PadBase* pad = Pad::GetPad(0))
	{
		pad->SetRawAnalogs(
			{MapStickAxis(data.leftStick.x), MapStickAxis(data.leftStick.y)},
			{MapStickAxis(data.rightStick.x), MapStickAxis(data.rightStick.y)});
		Pad::SetControllerState(0, PadDualshock2::Inputs::PAD_L2, data.analogButtons.l2 / 255.0f);
		Pad::SetControllerState(0, PadDualshock2::Inputs::PAD_R2, data.analogButtons.r2 / 255.0f);
	}
}

// (AI-assisted) Called only with the VM paused. Device limits and GSConfig belong
// to the GS thread; wait for that snapshot before showing the applied value.
static void ReadGameResolution()
{
	MTGS::RunOnGSThread([]() {
		s_max_game_upscale = (g_gs_device && GSIsHardwareRenderer()) ?
			std::clamp(GSGetMaxUpscaleMultiplier(g_gs_device->GetMaxTextureSize()), 1u, 4u) : 1u;
		const float configured = GSConfig.UpscaleMultiplier;
		// A corrupted/uninitialized value must never be exposed as a 68x or 20x
		// menu choice. The launcher intentionally exposes only 1x..4x.
		s_game_upscale = (std::isfinite(configured) && configured >= 1.0f && configured <= 4.0f) ?
			static_cast<unsigned>(configured + 0.5f) : 1u;
		s_game_upscale = std::min(s_game_upscale, s_max_game_upscale);
		s_game_aspect = std::clamp(static_cast<unsigned>(GSConfig.AspectRatio), 0u, 4u);
	});
	if (s_verbose_diag)
	{
		if (!MTGS::TimedWaitGS(2000, false, false, false))
			ProbeLog("pause step: ReadGameResolution TIMEOUT vsyncq=%d\n", MTGS::GetCurrentVsyncQueueSize());
	}
	else
		MTGS::WaitGS(false, false, false);
}

// (AI-assisted) Save states (emulator menu). PCSX2's own slot files in /data/PS4SX2/sstates
// ("<serial> (<crc>).NN.p2s"), written in the port's flat format (SaveState.cpp, eerec-282).
// The Save and Load rows each have their own slot (Left/Right moves only the selected row's).
static unsigned s_save_slot = 1;
static unsigned s_load_slot = 1;
static std::string s_state_status;
// True while VMHostPoll runs from RunVM's paused loop (outside VMManager::Execute).
static bool s_in_paused_loop = false;

// Square on the Save/Load rows deletes the row's slot after a second press (the first one asks).
static unsigned s_pending_delete_slot = 0;
static unsigned s_pending_delete_row = 0;

static std::string StateSlotPath(unsigned slot)
{
	return PS4SaveStates::SlotPath(slot);
}

static std::string DescribeStateSlot(unsigned slot)
{
	return PS4SaveStates::DescribeSlot(slot);
}

// (AI-assisted) Themes: Cross twice on "Main menu" and "Close PS4SX2"; the row that has been asked for.
static unsigned s_pending_leave_row = 0;

static void PublishGameMenu()
{
	std::array<std::string, 5> when, pictures;
	static_assert(std::tuple_size_v<decltype(when)> == PS4SaveStates::SlotCount);
	const PS4SaveStates::Game game = PS4SaveStates::RunningGame();
	for (unsigned slot = 1; slot <= PS4SaveStates::SlotCount; slot++)
	{
		when[slot - 1] = PS4SaveStates::SlotWhen(game, slot);
		pictures[slot - 1] = PS4SaveStates::SlotPicture(game, slot);
	}
	PS4GameMenu::SetInGameSlots(std::move(when), std::move(pictures));
	PS4GameMenu::SetInGameStateText(DescribeStateSlot(s_save_slot), DescribeStateSlot(s_load_slot), s_state_status);
	PS4GameMenu::SetInGameMenu(s_game_menu_open, s_game_menu_selection, s_game_upscale, s_max_game_upscale,
		s_game_aspect, s_game_show_performance_overlay, s_save_slot, s_load_slot);
}

static void SaveStateToCurrentSlot()
{
	const unsigned slot = s_save_slot;
	s_state_status = fmt::format("Saving to slot {}...", slot);
	PublishGameMenu();
	const auto t0 = Common::Timer::GetCurrentValue();
	// The game picture for the menus, without the menu over it and in the shape it has on the TV.
	std::vector<u32> pixels;
	u32 width = 0, height = 0;
	const bool copied = MTGS::SaveMemorySnapshot(s_game_aspect == 0 ? 854 : 640, 480, true, true, &width, &height, &pixels);
	const double picture_ms = Common::Timer::ConvertValueToMilliseconds(Common::Timer::GetCurrentValue() - t0);
	std::string error;
	VMManager::SaveStateToSlot(static_cast<s32>(slot), false,
		[&error](const std::string& message) { error = message.empty() ? "unknown error" : message; });
	const double ms = Common::Timer::ConvertValueToMilliseconds(Common::Timer::GetCurrentValue() - t0);
	if (error.empty())
	{
		s_state_status = fmt::format("Saved to slot {}.", slot);
		const std::string file = PS4SaveStates::PictureFile(StateSlotPath(slot));
		const bool written = copied && PS4StatePicture::Write(file, pixels, width, height);
		if (!written)
			unlink(file.c_str()); // no picture is better than the one of the state that was replaced
		ProbeLog("Save state picture: %ux%u copied=%d written=%d (copy %.0f ms)\n", width, height, copied ? 1 : 0, written ? 1 : 0, picture_ms);
	}
	else
		s_state_status = fmt::format("Save failed: {}", error);
	ProbeLog("Save state: slot=%u %s (%.0f ms) file=%s\n", slot, error.empty() ? "saved" : error.c_str(), ms,
		StateSlotPath(slot).c_str());
}

static bool LoadStateFromCurrentSlot()
{
	const unsigned slot = s_load_slot;
	s_state_status = fmt::format("Loading slot {}...", slot);
	PublishGameMenu();
	const auto t0 = Common::Timer::GetCurrentValue();
	Error error;
	const bool ok = VMManager::LoadStateFromSlot(static_cast<s32>(slot), false, &error);
	const double ms = Common::Timer::ConvertValueToMilliseconds(Common::Timer::GetCurrentValue() - t0);
	s_state_status = ok ? fmt::format("Loaded slot {}.", slot) :
	                      fmt::format("Load failed: {}", error.GetDescription());
	ProbeLog("Load state: slot=%u %s (%.0f ms)\n", slot, ok ? "loaded" : error.GetDescription().c_str(), ms);
	return ok;
}

namespace ImGuiManager
{
	void SetPerformanceHUDVisible(bool visible);
}
namespace ImGuiFullscreen
{
	void AddNotification(std::string key, float duration, std::string title, std::string text, std::string image_path);
}

// (AI-assisted) Menu themes: Cross on a game goes on from its newest save state. The game boots behind the
// loading screen; a second after its program has started the VM pauses and the paused loop in RunVM loads
// the slot, the same way as the emulator menu does. Needs proper testing on the console.
static unsigned s_continue_slot = 0;      // 0: nothing to do
static double s_continue_ready_at = -1.0; // when the game's program was first seen running
static std::string s_continue_problem;    // why the slot will not be loaded

// VMHostPoll, while the game runs. Only pauses; ContinueFromState does the work.
static void WaitToContinue(double elapsed, bool stop)
{
	if (stop)
	{
		s_continue_problem = "stopped with the menu buttons";
		VMManager::SetPaused(true);
	}
	else if (VMManager::Internal::HasBootedELF())
	{
		if (s_continue_ready_at < 0.0)
			s_continue_ready_at = elapsed;
		else if (elapsed - s_continue_ready_at >= 1.0)
		{
			ProbeLog("Continue: the game runs, pausing to load slot %u (%.1f s after the start)\n", s_continue_slot, elapsed);
			VMManager::SetPaused(true);
		}
	}
	else if (elapsed > 45.0)
	{
		s_continue_problem = "the game did not start in time";
		VMManager::SetPaused(true);
	}
}

// RunVM's paused loop, outside VMManager::Execute.
static void ContinueFromState()
{
	const unsigned slot = s_continue_slot;
	if (s_continue_problem.empty())
	{
		s_save_slot = s_load_slot = slot;
		if (!LoadStateFromCurrentSlot())
			s_continue_problem = s_state_status;
	}
	s_continue_slot = 0;
	s_state_status.clear();
	PS4GameMenu::HideLoading();
	if (!s_continue_problem.empty())
	{
		ProbeLog("Continue: slot %u not loaded: %s\n", slot, s_continue_problem.c_str());
		ImGuiFullscreen::AddNotification("ps4-continue", 8.0f, fmt::format("Slot {} was not loaded", slot),
			"The game started from the beginning. You can load it from the emulator menu (L1+R1+L3+R3).", {});
	}
	VMManager::SetPaused(false);
}

// (AI-assisted) Remote test link: the picture on the TV for the PC. Queued on the GS thread, so the caller goes on.
void ServiceRemoteScreenshot()
{
	if (!PS4Remote::TakeShotRequest())
		return;
	MTGS::RunOnGSThread([]() {
		std::vector<u32> pixels;
		u32 width = 0, height = 0;
		if (!g_gs_device || g_gs_device->GetRenderAPI() != RenderAPI::Vulkan ||
			!static_cast<GSDeviceVK*>(g_gs_device.get())->PS4CopyDisplay(&pixels, &width, &height))
			pixels.clear();
		PS4Remote::DeliverShot(std::move(pixels), width, height);
	});
}

// (AI-assisted) Remote test link: load a slot or go back to the main menu. Both happen in RunVM's paused loop, as
// from the emulator menu, so a running game is paused first. True when VMHostPoll has nothing more to do.
static bool s_remote_paused = false;
static bool HandleRemoteAction(VMState vm_state)
{
	if (s_continue_slot != 0)
		return false; // "Continue from save state" uses the same pause; the action waits for it
	const PS4Remote::Action action = PS4Remote::PendingAction();
	if (action.kind == PS4Remote::Action::Kind::None)
	{
		if (!s_remote_paused)
			return false;
		// The link dropped between the pause and the action.
		s_remote_paused = false;
		if (s_in_paused_loop && !s_game_menu_open)
			VMManager::SetPaused(false);
		return true;
	}
	if (vm_state == VMState::Running)
	{
		s_remote_paused = true;
		VMManager::SetPaused(true);
		return true;
	}
	if (!s_in_paused_loop)
		return true;
	s_remote_paused = false;
	PS4Remote::FinishAction();
	if (PS4Settings::IsOpen())
		PS4Settings::Close();
	s_game_menu_open = false;
	PS4GameMenu::SetInGameMenu(false, 0);
	if (action.kind == PS4Remote::Action::Kind::MainMenu)
	{
		s_return_to_main_menu.store(true, std::memory_order_release);
		ProbeLog("VM stop request: return to main menu (remote)\n");
		PS4Remote::Reply("ok menu");
		VMManager::SetState(VMState::Stopping);
		return true;
	}
	s_save_slot = s_load_slot = action.slot;
	if (LoadStateFromCurrentSlot())
		PS4Remote::Reply("ok load %u", action.slot);
	else
		PS4Remote::Reply("error load: %s", s_state_status.c_str());
	VMManager::SetPaused(false);
	return true;
}

static void ApplyPerformanceOverlay()
{
	const bool visible = s_game_show_performance_overlay;
	MTGS::RunOnGSThread([visible]() { ImGuiManager::SetPerformanceHUDVisible(visible); });
	MTGS::WaitGS(false, false, false);
	ProbeLog("Performance overlay: %s (session only)\n", visible ? "shown" : "hidden");
}

static void ApplyGameAspect(unsigned aspect)
{
	const auto value = static_cast<AspectRatioType>(std::clamp(aspect, 0u, 4u));
	// ApplySettings copies the CPU-side EmuConfig into GSConfig on the GS
	// thread. Calling ApplySettings from inside a GS callback queues a nested
	// callback and leaves the displayed aspect unchanged.
	EmuConfig.GS.AspectRatio = value;
	EmuConfig.CurrentAspectRatio = value;
	MTGS::ApplySettings();
	MTGS::WaitGS(false, false, false);
	ProbeLog("Aspect ratio applied: index=%u\n", aspect);
}

static void HostPollNow();

// Called at every whole event test, ~100,000 times a second: only the gate is here, so that the long function below is
// not brought into the instruction cache just to leave it again.
void VMHostPoll()
{
	++s_host_poll_calls;
	// (AI-assisted) Paused/menu input must not be gated by EE cycles - otherwise
	// the 16 ms paused loop (62 Hz) is throttled to one pad poll per 1024 calls
	// ~16 seconds, appearing as a hang when opening the emulator menu. Needs proper testing.
	const VMState vm_state_early = VMManager::GetState();
	const bool is_paused_menu = (vm_state_early == VMState::Paused) || s_game_menu_open;
	if (!is_paused_menu)
	{
		// Fast path: gate clock query and CPU queue draining first to avoid
		// atomic memory fences and state queries on ~600k events/s during FMV/DMA.
		// Needs proper testing across games.
		if (!s_host_poll_gate.ShouldCheckClock(cpuRegs.cycle))
			return;
	}
	HostPollNow();
}

static __noinline void HostPollNow()
{
	VMHostDrainCPUQueue();
	const VMState vm_state = VMManager::GetState();
	if (vm_state != VMState::Running && vm_state != VMState::Paused)
		return;
	++s_host_clock_checks;
	const double elapsed = s_run_timer.GetTimeSeconds();
	// (AI-assisted) Avoid a Pad syscall on every EE event; poll at most 100 times/s.
	// While paused/menu we still respect this 10 ms throttle for 100 Hz pad polling.
	if (elapsed - s_last_input < 0.01)
		return;
	s_last_input = elapsed;
	PS4ThreadCPUMetrics::Sample(PS4ThreadCPUMetrics::Role::EE);
	// (AI-assisted) Verbose 1s heartbeat when paused/menu open, 5s otherwise. Needs proper testing.
	const bool should_log_heartbeat = s_verbose_diag ?
		(s_game_menu_open || vm_state == VMState::Paused ? (elapsed - s_last_log >= 1.0) : (elapsed - s_last_log >= 2.0)) :
		(elapsed - s_last_log >= 5.0);
	if (should_log_heartbeat)
	{
		// Late loader logs still need migration, but never at EE event frequency.
		// Filesystem calls here are bounded by the heartbeat (normally 5 seconds).
		MigrateLegacyLogs();
		const double interval = elapsed - s_last_log;
		const double ee_mcycles = static_cast<u32>(cpuRegs.cycle - s_last_ee_cycle) / (interval * 1000000.0);
		const double host_polls_per_second = (s_host_poll_calls - s_last_host_poll_calls) / interval;
		const double host_clock_checks_per_second = (s_host_clock_checks - s_last_host_clock_checks) / interval;
		s_last_host_clock_checks = s_host_clock_checks;
		s_last_host_poll_calls = s_host_poll_calls;
		s_last_log = elapsed;
		s_last_ee_cycle = cpuRegs.cycle;
			ProbeLog("VM heartbeat: seconds=%.1f EE_PC=%08x IOP_PC=%08x EE_cycles=%u EE_Mcycles_per_second=%.2f "
				 "Host_polls_per_second=%.0f Host_clock_checks_per_second=%.0f CPU_queue_drain_locks=%llu verbose=%d paused=%d menu=%d vsyncq=%d\n",
			elapsed, cpuRegs.pc, psxRegs.pc,
			cpuRegs.cycle, ee_mcycles, host_polls_per_second, host_clock_checks_per_second,
			static_cast<unsigned long long>(VMHostGetCPUQueueLockCount()), s_verbose_diag ? 1 : 0,
			vm_state == VMState::Paused ? 1 : 0, s_game_menu_open ? 1 : 0, MTGS::GetCurrentVsyncQueueSize());
		// Live telemetry heartbeat (PC debug server). Needs proper testing.
		{
			const double boot_s = PS4Telemetry::GetBootSeconds();
			const char* game = s_selected_game.empty() ? "" : s_selected_game.c_str();
			PS4Telemetry::Heartbeat(boot_s, elapsed, cpuRegs.pc, psxRegs.pc,
				ee_mcycles, host_polls_per_second, host_clock_checks_per_second,
				static_cast<int>(vm_state), s_game_menu_open, MTGS::GetCurrentVsyncQueueSize(), game);
		}
		if (s_verbose_diag && g_gs_device)
		{
			if (auto* vkdev = dynamic_cast<GSDeviceVK*>(g_gs_device.get()))
				ProbeLog("GS verbose: completed_fence=%llu current_fence=%llu deferred_flip=%d\n",
					(unsigned long long)vkdev->GetCompletedFenceCounter(), (unsigned long long)vkdev->GetCurrentFenceCounter(),
					vkdev->PS4HasDeferredFlip() ? 1 : 0);
		}
		PS4EEHotspots::LogInterval(interval);
		// Read on the owning EE thread, once per heartbeat. No MMIO reads or
		// worker calls here: observing a stalled IPU must not advance it.
		ProbeLog("IPU state: ctrl=%08x cmd=%08x index=%d pos=%d,%d,%d,%d,%d,%d "
			"IFC=%u OFC=%u BP=%u FP=%u wait_to=%d wait_from=%d requested=%d "
			"dma_to_qwc=%u dma_to_str=%u dma_from_qwc=%u dma_from_str=%u\n",
			ipuRegs.ctrl._u32, ipu_cmd.current, ipu_cmd.index,
			ipu_cmd.pos[0], ipu_cmd.pos[1], ipu_cmd.pos[2], ipu_cmd.pos[3], ipu_cmd.pos[4], ipu_cmd.pos[5],
			g_BP.IFC, static_cast<u32>(ipuRegs.ctrl.OFC), g_BP.BP, g_BP.FP,
			IPUCoreStatus.WaitingOnIPUTo, IPUCoreStatus.WaitingOnIPUFrom, IPUCoreStatus.DataRequested,
			ipu1ch.qwc, static_cast<u32>(ipu1ch.chcr.STR), ipu0ch.qwc, static_cast<u32>(ipu0ch.chcr.STR));
		PS4Audio::LogStatus();
		PS4ProbeLogger::LogStatus();
		// Do not attribute host logging/control work to the following guest gap.
		PS4EEEventProfile::s_sampling.gap_pending = false;
		PS4EEEventProfile::LogGaps(interval);
#if defined(PCSX2_PS4_VM_BOOT_JIT)
		ProbeLog("EE JIT cumulative: compiles=%u discards=%u page_resets=%u full_resets=%u write_faults=%u\n",
			g_orbis_rec_compiles.load(std::memory_order_relaxed), g_orbis_rec_discards.load(std::memory_order_relaxed),
			g_orbis_rec_page_resets.load(std::memory_order_relaxed), g_orbis_rec_full_resets.load(std::memory_order_relaxed),
			g_orbis_rec_faults.load(std::memory_order_relaxed));
		{
			const PS4RecTimes times = std::exchange(g_ps4_rec_times, PS4RecTimes{});
			constexpr double tsc_per_ms = 1.6e6; // rough: Jaguar TSC ~1.6 GHz
			ProbeLog("EE translation: interval=%.2f blocks=%u ms=%.1f list_ms=%.1f (part of it) longest_ms=%.2f clears=%u clear_ms=%.1f\n",
				interval, times.blocks, times.translate_ticks / tsc_per_ms, times.list_ticks / tsc_per_ms,
				times.longest_ticks / tsc_per_ms, times.clears, times.clear_ticks / tsc_per_ms);
		}
		if (const PS4ShaderCompiler::Times shaders = PS4ShaderCompiler::TakeTimes(); shaders.shaders != 0)
			ProbeLog("New shaders: count=%u ms=%.1f longest_ms=%.1f (the GS thread waits for these)\n",
				shaders.shaders, shaders.total_ms, shaders.longest_ms);
		if (const u32 memory = PS4ShaderFile::s_from_memory.exchange(0), disk = PS4ShaderFile::s_from_disk.exchange(0); memory + disk != 0)
			ProbeLog("Shader file: from_memory=%u from_disk=%u disk_ms=%.1f longest_ms=%.1f\n", memory, disk,
				PS4ShaderFile::s_disk_ticks.exchange(0) / 1.6e6, PS4ShaderFile::s_disk_longest.exchange(0) / 1.6e6);
		ProbeLog("VTLB cached access sites compiled: quad_reads=%llu writes=%llu (not runtime calls)\n",
			static_cast<unsigned long long>(g_ps4_vtlb_cached_quad_reads),
			static_cast<unsigned long long>(g_ps4_vtlb_cached_writes));
		ProbeLog("EE multi-block wait cumulative: blocks=%llu fast_forwards=%llu skipped_iterations=%llu\n",
			static_cast<unsigned long long>(g_ps4_multiblock_wait_blocks),
			static_cast<unsigned long long>(g_ps4_multiblock_wait_runs),
			static_cast<unsigned long long>(g_ps4_multiblock_wait_iterations));
		{
			static u64 s_last_tests = 0;
			const u64 tests = g_orbis_ee_evtests.load(std::memory_order_relaxed);
			const PS4WaitSkip::Counters waits = std::exchange(PS4WaitSkip::s_count, PS4WaitSkip::Counters{});
			const auto rate = [interval](std::uint64_t count) { return interval > 0.0 ? static_cast<double>(count) / interval : 0.0; };
			ProbeLog("EE waiting per second: event_tests=%.0f status_skipped=%.0f status_kept=%.0f vif1_waits=%.0f vif1_steps=%.0f ipu_skips=%.0f ipu_mcycles=%.2f handovers=%.0f idle_skips=%.0f idle_mcycles=%.2f light=%.0f\n",
				rate(tests - std::exchange(s_last_tests, tests)), rate(waits.status_skips), rate(waits.status_kept),
				rate(waits.vif1_waits), rate(waits.vif1_steps), rate(waits.ipu_skips), rate(waits.ipu_cycles) / 1e6,
				rate(waits.yields), rate(waits.yield_skips), rate(waits.yield_cycles) / 1e6, rate(waits.light_events));
			static u64 s_last_packets[3] = {}; // passes, unpacks, kicks
			u64 stats[8];
			OrbisEEStats(stats);
			ProbeLog("VIF1 packets per second: passes=%.0f in_place=%.0f vu_unpacks=%.0f vu_kicks=%.0f vu_kicks_saved=%.0f simple=%.0f\n",
				rate(stats[1] - std::exchange(s_last_packets[0], stats[1])), rate(waits.vif1_in_place),
				rate(stats[4] - std::exchange(s_last_packets[1], stats[4])),
				rate(stats[5] - std::exchange(s_last_packets[2], stats[5])), rate(waits.vu_kicks_saved), rate(waits.vif1_packets));
			ProbeLog("VU1 unpacks per second: after_a_flush=%.0f (of vu_unpacks)\n", rate(waits.vu_unpacks_flushed));
			if (PS4UnpackAhead::s_on)
			{
				PS4UnpackAhead::Counters& c = PS4UnpackAhead::s_count;
				static u64 last[9] = {};
				const u64 now[9] = {c.ahead.load(std::memory_order_relaxed), c.self.load(std::memory_order_relaxed), c.left.load(std::memory_order_relaxed),
					c.batches.load(std::memory_order_relaxed), c.quads.load(std::memory_order_relaxed), c.runs.load(std::memory_order_relaxed),
					c.sleeps.load(std::memory_order_relaxed), c.waits.load(std::memory_order_relaxed), c.wait_ticks.load(std::memory_order_relaxed)};
				double r[9];
				for (int i = 0; i < 9; i++)
					r[i] = rate(now[i] - std::exchange(last[i], now[i]));
				static u64 last_cpu = 0;
				const u64 cpu = PS4ThreadCPUMetrics::Read(PS4ThreadCPUMetrics::Role::Unpacks);
				ProbeLog("VU1 unpacks ahead per second: by_helper=%.0f by_vu1=%.0f left_to_vu1=%.0f batches=%.0f quadwords=%.0f runs=%.0f sleeps=%.0f lock_waits=%.0f lock_wait_ms=%.2f longest_us=%.0f helper_ms=%.1f\n",
					r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8] / 1.6e6, c.longest_wait.exchange(0, std::memory_order_relaxed) / 1.6e3,
					rate(cpu - std::exchange(last_cpu, cpu)) / 1000.0);
			}
			ProbeLog("Turns per second: vu0_starts=%.0f vu0_at_once=%.0f vu0_runs=%.0f iop_turns=%.0f iop_idle=%.0f\n",
				rate(waits.vu0_starts), rate(waits.vu0_at_once), rate(waits.vu0_runs), rate(waits.iop_turns), rate(waits.iop_idle_turns));
			if (const u32 programs = PS4VuFlags::s_programs.load(std::memory_order_relaxed))
				ProbeLog("VU1 programs so far: made=%u without_status_flags=%u memory_looks=%u own_exits=%u mac_on_exit=%u\n", programs,
					PS4VuFlags::s_without.load(std::memory_order_relaxed), PS4VuFlags::s_scans.load(std::memory_order_relaxed),
					PS4VuFlags::s_branches.load(std::memory_order_relaxed), PS4VuFlags::s_later.load(std::memory_order_relaxed));
			if (const u32 apart = PS4VuBlocks::s_apart.load(std::memory_order_relaxed), inside = PS4VuBlocks::s_inside.load(std::memory_order_relaxed); apart + inside)
				ProbeLog("VU blocks so far: exits_apart=%u exits_inside=%u near_jumps=%u\n", apart, inside, PS4VuBlocks::s_jumps.load(std::memory_order_relaxed));
			if (PS4MacroFlags::s_on)
				ProbeLog("EE calculations so far: with_flags=%u without_flags=%u all_needed_by=%08x\n", PS4MacroFlags::s_made.load(std::memory_order_relaxed),
					PS4MacroFlags::s_left_out.load(std::memory_order_relaxed), PS4MacroFlags::s_reader.load(std::memory_order_relaxed));
			{
				static u64 last_strips = 0, last_all = 0; // (AI-assisted) see ps4/core/StripKickPS4.h
				const u64 strips = PS4StripKick::s_vertices.load(std::memory_order_relaxed), all = PS4StripKick::s_all.load(std::memory_order_relaxed);
				ProbeLog("GS vertices since the last line: in_strips=%llu one_by_one=%llu\n", static_cast<unsigned long long>(strips - last_strips),
					static_cast<unsigned long long>((all - last_all) - (strips - last_strips)));
				last_strips = strips;
				last_all = all;
				static u64 last_written = 0, last_skipped = 0; // see ps4/core/GSPagesPS4.h
				const u64 written = PS4GSPages::s_written.load(std::memory_order_relaxed), skipped = PS4GSPages::s_skipped.load(std::memory_order_relaxed);
				ProbeLog("GS pages cleared since the last line: written=%llu already_so=%llu\n", static_cast<unsigned long long>(written - last_written),
					static_cast<unsigned long long>(skipped - last_skipped));
				last_written = written;
				last_skipped = skipped;
			}
			if (PS4WaitSkip::s_on.call_returns)
			{
				u32 misses = 0, forgotten = 0;
				PS4TakeReturnCounts(&misses, &forgotten);
				ProbeLog("EE calls per second: returns_missed=%.0f all_forgotten=%.0f\n", rate(misses), rate(forgotten));
			}
			// What the EE thread waited for: milliseconds a second, and the longest single wait.
			const auto wait = [&rate](PS4EEWait::Kind kind) { return rate(PS4EEWait::s_times[kind].ticks) / 1.6e6; };
			const auto longest = [](PS4EEWait::Kind kind) { return static_cast<double>(PS4EEWait::s_times[kind].longest) / 1.6e6; };
			ProbeLog("EE waits: ms_per_s vu1=%.1f gs=%.1f frames=%.1f ring=%.1f limiter=%.1f disc=%.1f longest_ms vu1=%.1f gs=%.1f frames=%.1f ring=%.1f limiter=%.1f disc=%.1f\n",
				wait(PS4EEWait::VU1), wait(PS4EEWait::GS), wait(PS4EEWait::Frames), wait(PS4EEWait::Ring), wait(PS4EEWait::Limiter), wait(PS4EEWait::Disc),
				longest(PS4EEWait::VU1), longest(PS4EEWait::GS), longest(PS4EEWait::Frames), longest(PS4EEWait::Ring), longest(PS4EEWait::Limiter), longest(PS4EEWait::Disc));
			for (PS4EEWait::Time& time : PS4EEWait::s_times)
				time = {};
			// The same waits for VU1 by the code that asked for them (addresses for live-logs/vu1_waits.py).
			if (PS4EEWait::s_vu1_places[0].address)
			{
				std::string places;
				for (PS4EEWait::Place& place : PS4EEWait::s_vu1_places)
				{
					if (place.address)
						places += fmt::format(" {:x}={:.1f}", reinterpret_cast<uintptr_t>(place.address), rate(place.ticks) / 1.6e6);
					place = {};
				}
				ProbeLog("EE waits for VU1: ms_per_s by caller%s\n", places.c_str());
			}
			// VU0 programs that use VU1's registers: reads that need no wait, and the waits by address (400-41f VF, 420-43f VI).
			if (std::string registers; waits.vu1_reg_reads + waits.vu1_no_reg_reads != 0 || PS4EEWait::s_vu1_registers[0].count != 0)
			{
				for (PS4EEWait::Register& entry : PS4EEWait::s_vu1_registers)
				{
					if (entry.count != 0)
						registers += fmt::format(" {}{:04x}={:.0f}/{:.1f}ms", (entry.key >> 16) ? "read_" : "write_", entry.key & 0xffff, rate(entry.count), rate(entry.ticks) / 1.6e6);
					entry = {};
				}
				ProbeLog("VU0 uses VU1 registers per second: no_wait=%.0f no_register=%.0f waits:%s\n", rate(waits.vu1_reg_reads), rate(waits.vu1_no_reg_reads), registers.empty() ? " none" : registers.c_str());
			}
			// The waits for the GS thread by the code that asked for them, and the pictures that the game reads back.
			if (PS4EEWait::s_gs_places[0].address)
			{
				std::string places;
				for (PS4EEWait::Place& place : PS4EEWait::s_gs_places)
				{
					if (place.address)
						places += fmt::format(" {:x}={:.1f}", reinterpret_cast<uintptr_t>(place.address), rate(place.ticks) / 1.6e6);
					place = {};
				}
				ProbeLog("EE waits for the GS thread: ms_per_s by caller%s\n", places.c_str());
			}
			for (PS4EEWait::ReadBack& entry : PS4EEWait::s_read_backs)
			{
				if (entry.count != 0)
					ProbeLog("Picture read back: per_s=%.1f one_frame_late=%.1f ms_per_s=%.1f quadwords=%.0f from=%04x width=%u format=%02x size=%ux%u\n",
						rate(entry.count), rate(entry.late), rate(entry.ticks) / 1.6e6, static_cast<double>(entry.quadwords) / static_cast<double>(entry.count),
						static_cast<unsigned>(entry.buffer & 0x3fff), static_cast<unsigned>((entry.buffer >> 16) & 0x3f), static_cast<unsigned>((entry.buffer >> 24) & 0x3f),
						static_cast<unsigned>(entry.size & 0xfff), static_cast<unsigned>((entry.size >> 32) & 0xfff));
				entry = {};
			}
			if (PS4EEEventProfile::s_sampling.enabled)
			{
				const auto& due = waits.due;
				ProbeLog("EE event causes per second: vif0=%.0f vif1=%.0f gif=%.0f from_ipu=%.0f to_ipu=%.0f sif0=%.0f sif1=%.0f from_spr=%.0f to_spr=%.0f mfifo_vif=%.0f mfifo_gif=%.0f vu0_finish=%.0f vu1_finish=%.0f ipu=%.0f mtvu=%.0f other=%.0f\n",
					rate(due[DMAC_VIF0]), rate(due[DMAC_VIF1]), rate(due[DMAC_GIF]), rate(due[DMAC_FROM_IPU]), rate(due[DMAC_TO_IPU]),
					rate(due[DMAC_SIF0]), rate(due[DMAC_SIF1]), rate(due[DMAC_FROM_SPR]), rate(due[DMAC_TO_SPR]),
					rate(due[DMAC_MFIFO_VIF]), rate(due[DMAC_MFIFO_GIF]), rate(due[VIF_VU0_FINISH]), rate(due[VIF_VU1_FINISH]),
					rate(due[IPU_PROCESS]), rate(due[VU_MTVU_BUSY]), rate(due[32]));
			}
		}
		ProbeLog("EE byte-copy fusion cumulative: blocks=%llu runs=%llu bytes=%llu\n",
			static_cast<unsigned long long>(g_ps4_bytecopy_blocks),
			static_cast<unsigned long long>(g_ps4_bytecopy_runs),
			static_cast<unsigned long long>(g_ps4_bytecopy_bytes));
		ProbeLog("EE byte-copy native fallback: short=%llu deadline=%llu mapping=%llu state=%llu scratch_batches=%llu last_declined_source=%08x last_declined_destination=%08x\n",
			static_cast<unsigned long long>(g_ps4_bytecopy_short),
			static_cast<unsigned long long>(g_ps4_bytecopy_deadline),
			static_cast<unsigned long long>(g_ps4_bytecopy_mapping),
			static_cast<unsigned long long>(g_ps4_bytecopy_state),
			static_cast<unsigned long long>(g_ps4_bytecopy_scratch),
			g_ps4_bytecopy_last_source, g_ps4_bytecopy_last_destination);
#endif
	}
	// (AI-assisted) Even when heartbeat throttled, keep a 1s paused tick visible. Needs proper testing.
	if (s_verbose_diag && (s_game_menu_open || vm_state == VMState::Paused) && elapsed - s_last_pause_log >= 1.0)
	{
		s_last_pause_log = elapsed;
		ProbeLog("VM paused heartbeat: seconds=%.1f EE_PC=%08x IOP_PC=%08x vsyncq=%d\n",
			elapsed, cpuRegs.pc, psxRegs.pc, MTGS::GetCurrentVsyncQueueSize());
		PS4ProbeLogger::LogStatus();
	}
	PS4Remote::SetState(vm_state == VMState::Paused ? PS4Remote::State::Paused : PS4Remote::State::Game);
	PS4Remote::SetGameStarted(VMManager::Internal::HasBootedELF());
	ServiceRemoteScreenshot();
	if (HandleRemoteAction(vm_state))
		return;
	OrbisPadData buttons{};
	const bool pad_read = PS4Remote::ReadPad(s_pad, &buttons, g_FrameCount, vm_state == VMState::Running) == 0 && buttons.connected;
	if (!pad_read)
		buttons = {};
	const u32 raw = buttons.buttons;
	const u32 pressed = raw & ~s_previous_host_buttons;
	s_previous_host_buttons = raw;
	s_blocked_pad_buttons &= raw;
	// (AI-assisted) L1+R1+L3+R3: L3+R3 alone is a game control in some games (rage mode in God of War).
	constexpr u32 menu_chord = ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_R1 | ORBIS_PAD_BUTTON_L3 | ORBIS_PAD_BUTTON_R3;
	const bool chord_edge = (raw & menu_chord) == menu_chord && !s_menu_chord_latched;
	const bool analog_left = pad_read && buttons.leftStick.x < 72;
	const bool analog_right = pad_read && buttons.leftStick.x > 184;
	const bool analog_up = pad_read && buttons.leftStick.y < 72;
	const bool analog_down = pad_read && buttons.leftStick.y > 184;
	if ((raw & menu_chord) == 0)
		s_menu_chord_latched = false;
	else if (chord_edge)
		s_menu_chord_latched = true;

	if (s_continue_slot != 0 && vm_state == VMState::Running)
	{
		WaitToContinue(elapsed, chord_edge);
		s_blocked_pad_buttons |= raw; // no buttons for the game behind the loading screen
		if (VMManager::GetState() != VMState::Running)
			return;
	}

	// (AI-assisted) Keep raw edges separate from guest buttons. Release all guest
	// controls on pause; consume held menu buttons until released on resume.
	const bool menu_was_open = s_game_menu_open;
	if (chord_edge && !s_game_menu_open && vm_state == VMState::Running)
	{
		s_game_menu_open = true;
		s_game_menu_selection = 0;
		s_game_menu_direction = 0;
		s_state_status.clear();
		s_pending_leave_row = 0;
		s_game_menu_next_repeat = elapsed;
	}
	if (!pad_read || s_game_menu_open || vm_state == VMState::Paused)
	{
		buttons = {};
		buttons.leftStick.x = buttons.leftStick.y = 128;
		buttons.rightStick.x = buttons.rightStick.y = 128;
	}
	else
		buttons.buttons &= ~s_blocked_pad_buttons;
	VMHostUpdateController(buttons);
	if (!menu_was_open && s_game_menu_open)
	{
		// (AI-assisted) Verbose bracket to isolate which pause step hangs. Needs proper testing.
		const auto pause_t0 = Common::Timer::GetCurrentValue();
		ProbeLog("pause chord: raw=%08x pressed=%08x vm_state=%d EE_PC=%08x IOP_PC=%08x vsyncq=%d\n",
			raw, pressed, static_cast<int>(vm_state), cpuRegs.pc, psxRegs.pc, MTGS::GetCurrentVsyncQueueSize());
		ProbeLog("pause step: SetPaused(true) begin\n");
		const auto setpause_t0 = Common::Timer::GetCurrentValue();
		if (s_verbose_diag)
		{
			// Diagnostic: try timed VU+GS drain, log on timeout instead of infinite hang.
			const bool vu_ok = true; // VMManager::SetPaused does vu1Thread.WaitVU internally; we bracket around full SetPaused
			if (!MTGS::TimedWaitGS(0, false, false, false))
			{
				// Probe: GS not idle before pause - this is informational, real drain is inside SetPaused
			}
			VMManager::SetPaused(true);
			(void)vu_ok;
		}
		else
		{
			VMManager::SetPaused(true);
		}
		ProbeLog("pause step: SetPaused done dur_ms=%.2f state=%d\n",
			Common::Timer::ConvertValueToMilliseconds(Common::Timer::GetCurrentValue() - setpause_t0),
			static_cast<int>(VMManager::GetState()));
		ProbeLog("pause step: FlushPipelineCache queue begin vsyncq=%d\n", MTGS::GetCurrentVsyncQueueSize());
		MTGS::RunOnGSThread([]() {
			ProbeLog("GS: FlushPipelineCache begin\n");
			if (g_vulkan_shader_cache)
				g_vulkan_shader_cache->FlushPipelineCache();
			ProbeLog("GS: FlushPipelineCache end\n");
		});
		ProbeLog("pause step: ReadGameResolution begin\n");
		const auto readres_t0 = Common::Timer::GetCurrentValue();
		ReadGameResolution();
		ProbeLog("pause step: ReadGameResolution done dur_ms=%.2f vsyncq=%d\n",
			Common::Timer::ConvertValueToMilliseconds(Common::Timer::GetCurrentValue() - readres_t0),
			MTGS::GetCurrentVsyncQueueSize());
		ProbeLog("pause step: PublishGameMenu begin\n");
		PublishGameMenu();
		ProbeLog("Emulator menu: opened with L1+R1+L3+R3 total_ms=%.2f verbose=%d\n",
			Common::Timer::ConvertValueToMilliseconds(Common::Timer::GetCurrentValue() - pause_t0), s_verbose_diag ? 1 : 0);
		return;
	}
	if (!s_game_menu_open)
		return;

	if (PS4Settings::IsOpen())
	{
		if (!chord_edge)
		{
			// (AI-assisted) In a theme Cross, Square, L2 and R2 have their own meaning.
			if (PS4GameMenu::Themed() && !(pressed & ORBIS_PAD_BUTTON_CIRCLE) && PS4GameMenu::HandleThemeSettingsButtons(pressed))
				return;
			// (AI-assisted) Game settings page: Circle goes back to the pause menu.
			if (pressed & ORBIS_PAD_BUTTON_CIRCLE)
			{
				PS4Settings::HandleInput(PS4Settings::Input::Cancel);
				// Saved values may have changed the resolution or aspect ratio.
				ReadGameResolution();
				PublishGameMenu();
				s_game_menu_direction = 0;
				return;
			}
			if (pressed & ORBIS_PAD_BUTTON_CROSS)
			{
				PS4Settings::HandleInput(PS4Settings::Input::Confirm);
				return;
			}
			if (pressed & ORBIS_PAD_BUTTON_SQUARE)
			{
				PS4Settings::HandleInput(PS4Settings::Input::Reset); // Classic: deletes a save state
				return;
			}
			u32 navigation = 0;
			if (raw & ORBIS_PAD_BUTTON_UP || analog_up)
				navigation = ORBIS_PAD_BUTTON_UP;
			else if (raw & ORBIS_PAD_BUTTON_DOWN || analog_down)
				navigation = ORBIS_PAD_BUTTON_DOWN;
			else if (raw & ORBIS_PAD_BUTTON_LEFT || analog_left)
				navigation = ORBIS_PAD_BUTTON_LEFT;
			else if (raw & ORBIS_PAD_BUTTON_RIGHT || analog_right)
				navigation = ORBIS_PAD_BUTTON_RIGHT;
			if (navigation && (navigation != s_game_menu_direction || elapsed >= s_game_menu_next_repeat))
			{
				s_game_menu_next_repeat = elapsed + (navigation == s_game_menu_direction ? 0.12 : 0.35);
				PS4Settings::HandleInput(navigation == ORBIS_PAD_BUTTON_UP   ? PS4Settings::Input::Up :
				                         navigation == ORBIS_PAD_BUTTON_DOWN ? PS4Settings::Input::Down :
				                         navigation == ORBIS_PAD_BUTTON_LEFT ? PS4Settings::Input::Left :
				                                                               PS4Settings::Input::Right);
			}
			s_game_menu_direction = navigation;
			return;
		}
		// The menu chord on the settings page resumes the game directly.
		PS4Settings::Close();
	}

	using namespace PS4GameMenu;
	const bool cancel = (pressed & ORBIS_PAD_BUTTON_CIRCLE) != 0 || chord_edge;
	const bool confirm = (pressed & ORBIS_PAD_BUTTON_CROSS) != 0;
	const unsigned row = s_game_menu_selection;
	if (confirm && row == RowGameSettings && !cancel)
	{
		// (AI-assisted) Game settings page; the pause panel is hidden while it is open.
		if (PS4Settings::OpenGame(PS4GameMenu::SelectedTitle()))
			PS4GameMenu::SetInGameMenu(false, 0);
		s_game_menu_direction = 0;
		return;
	}
	if ((pressed & ORBIS_PAD_BUTTON_SQUARE) && !cancel && (row == RowSaveState || row == RowLoadState))
	{
		// (AI-assisted) Delete the selected row's slot: the first Square asks, the second deletes.
		const unsigned slot = row == RowSaveState ? s_save_slot : s_load_slot;
		if (!PS4SaveStates::SlotUsed(slot))
		{
			s_state_status = fmt::format("Slot {} is empty.", slot);
			s_pending_delete_slot = 0;
		}
		else if (s_pending_delete_slot == slot && s_pending_delete_row == row)
		{
			std::string message;
			PS4SaveStates::DeleteSlot(slot, &message);
			s_state_status = message;
			s_pending_delete_slot = 0;
			ProbeLog("Delete state: slot=%u %s\n", slot, message.c_str());
		}
		else
		{
			s_pending_delete_slot = slot;
			s_pending_delete_row = row;
			s_state_status = fmt::format("Press Square again to delete slot {}.", slot);
		}
		s_game_menu_direction = 0;
		PublishGameMenu();
		return;
	}
	if (pressed || chord_edge)
		s_pending_delete_slot = 0; // any other button cancels a pending delete
	if (confirm && !cancel && PS4GameMenu::Themed() && (row == RowMainMenu || row == RowExit) && s_pending_leave_row != row)
	{
		// (AI-assisted) What was not saved in the game is lost, so the themes ask first.
		s_pending_leave_row = row;
		s_state_status = row == RowMainMenu ? "Press Cross again to go to the main menu. Progress that is not saved is lost." :
		                                      "Press Cross again to close PS4SX2. Progress that is not saved is lost.";
		PublishGameMenu();
		return;
	}
	if (pressed && !confirm && s_pending_leave_row != 0)
	{
		s_pending_leave_row = 0;
		s_state_status.clear();
		PublishGameMenu();
	}
	if (confirm && !cancel && (row == RowSaveState || row == RowLoadState))
	{
		// (AI-assisted) Only from the paused loop in RunVM (outside VMManager::Execute), where
		// PCSX2 itself saves and loads states. The first presses can arrive from inside the JIT.
		if (!s_in_paused_loop)
			return;
		s_game_menu_direction = 0;
		// Not while the BIOS is still starting the game (fast boot, ELF not entered yet): Spider-Man 2
		// loaded from there ran on with broken VU1/GIF data ("GS packet size exceeded VU memory size")
		// and never reached a frame (PKG-31 test). Loading once the game runs worked.
		if (!VMManager::Internal::HasBootedELF())
		{
			s_state_status = "The game is still starting. Wait until it is running, then try again.";
			ProbeLog("%s state: refused, the game ELF has not started yet (fast boot in progress=%d)\n",
				row == RowSaveState ? "Save" : "Load", VMManager::Internal::IsFastBootInProgress() ? 1 : 0);
			PublishGameMenu();
			return;
		}
		if (row == RowSaveState)
		{
			SaveStateToCurrentSlot();
			PublishGameMenu();
			return;
		}
		if (LoadStateFromCurrentSlot())
		{
			s_game_menu_open = false;
			s_blocked_pad_buttons |= raw;
			PS4GameMenu::SetInGameMenu(false, 0);
			ProbeLog("Emulator menu: resume after loading a state\n");
			VMManager::SetPaused(false);
		}
		else
			PublishGameMenu();
		return;
	}
	const bool adjustable_row = row == RowResolution || row == RowAspect || row == RowOverlay ||
	                            row == RowSaveState || row == RowLoadState;
	if (cancel || (confirm && !adjustable_row))
	{
		s_game_menu_open = false;
		s_blocked_pad_buttons |= raw;
		PS4GameMenu::SetInGameMenu(false, 0);
		if (!cancel && row == RowMainMenu)
		{
			s_return_to_main_menu.store(true, std::memory_order_release);
			ProbeLog("VM stop request: return to main menu\n");
			VMManager::SetState(VMState::Stopping);
		}
		else if (!cancel && row == RowExit)
		{
			ProbeLog("VM stop request: exit application\n");
			VMManager::SetState(VMState::Stopping);
		}
		else
		{
			ProbeLog("Emulator menu: resume\n");
			VMManager::SetPaused(false);
		}
	}
	else
	{
		if (confirm && row == RowOverlay)
		{
			s_game_show_performance_overlay = !s_game_show_performance_overlay;
			ApplyPerformanceOverlay();
			PublishGameMenu();
			s_game_menu_direction = 0;
			return;
		}
		u32 navigation = 0;
		if (raw & ORBIS_PAD_BUTTON_UP || analog_up)
			navigation = ORBIS_PAD_BUTTON_UP;
		else if (raw & ORBIS_PAD_BUTTON_DOWN || analog_down)
			navigation = ORBIS_PAD_BUTTON_DOWN;
		else if (raw & ORBIS_PAD_BUTTON_LEFT || analog_left)
			navigation = ORBIS_PAD_BUTTON_LEFT;
		else if (raw & ORBIS_PAD_BUTTON_RIGHT || analog_right)
			navigation = ORBIS_PAD_BUTTON_RIGHT;
		if (navigation && (navigation != s_game_menu_direction || elapsed >= s_game_menu_next_repeat))
		{
			s_game_menu_next_repeat = elapsed + (navigation == s_game_menu_direction ? 0.12 : 0.35);
			if (navigation == ORBIS_PAD_BUTTON_UP || navigation == ORBIS_PAD_BUTTON_DOWN)
			{
				s_game_menu_selection = StepInGameRow(s_game_menu_selection, navigation == ORBIS_PAD_BUTTON_UP ? -1 : 1);
				if (s_pending_leave_row != 0)
				{
					s_pending_leave_row = 0; // moved away with the stick
					s_state_status.clear();
				}
			}
			else if (adjustable_row)
			{
				const int delta = navigation == ORBIS_PAD_BUTTON_LEFT ? -1 : 1;
				if (row == RowResolution)
				{
					const unsigned requested = static_cast<unsigned>(std::clamp(static_cast<int>(s_game_upscale) + delta,
						1, static_cast<int>(s_max_game_upscale)));
					if (requested != s_game_upscale)
					{
						EmuConfig.GS.UpscaleMultiplier = static_cast<float>(requested);
						MTGS::ApplySettings();
						ReadGameResolution();
						EmuConfig.GS.UpscaleMultiplier = static_cast<float>(s_game_upscale);
						ProbeLog("Internal resolution: requested=%ux applied=%ux menu_limit=%ux (session only)\n",
							requested, s_game_upscale, s_max_game_upscale);
					}
				}
				else if (row == RowAspect)
				{
					s_game_aspect = static_cast<unsigned>((static_cast<int>(s_game_aspect) + delta + 5) % 5);
					ApplyGameAspect(s_game_aspect);
					ProbeLog("Aspect ratio: index=%u (session only)\n", s_game_aspect);
				}
				else if (row == RowOverlay)
				{
					s_game_show_performance_overlay = !s_game_show_performance_overlay;
					ApplyPerformanceOverlay();
				}
				else
				{
					// Only the selected row's slot moves, 1..SaveStateSlots, wrapping around.
					unsigned& slot = row == RowSaveState ? s_save_slot : s_load_slot;
					slot = static_cast<unsigned>((static_cast<int>(slot) - 1 + delta +
						static_cast<int>(SaveStateSlots)) % static_cast<int>(SaveStateSlots)) + 1;
					s_state_status.clear();
				}
			}
			PublishGameMenu();
		}
		s_game_menu_direction = navigation;
	}
}

static void PrepareEmulatorFolders(SettingsInterface& settings)
{
	// (AI-assisted) Initialize the same paths before the launcher and the VM.
	// Settings must be absolute before LoadConfig derives its debugger paths.
	EmuFolders::AppRoot = "/app0";
	EmuFolders::DataRoot = "/data/PS4SX2";
	EmuFolders::Resources = "/app0/resources";
	EmuFolders::Settings = "/data/PS4SX2/inis";
	EmuFolders::LoadConfig(settings);
	EmuFolders::Bios = "/data/PS4SX2/bios";
	EmuFolders::Logs = "/data/PS4SX2/logs";
	EmuFolders::Cache = "/data/PS4SX2/cache/vm-boot";
	const char* paths[] = {
		EmuFolders::DataRoot.c_str(), EmuFolders::Settings.c_str(),
		EmuFolders::Bios.c_str(), "/data/PS4SX2/roms", "/data/PS4SX2/games",
		EmuFolders::MemoryCards.c_str(), EmuFolders::Savestates.c_str(),
		EmuFolders::Snapshots.c_str(), EmuFolders::Logs.c_str(),
		EmuFolders::Cheats.c_str(), EmuFolders::Patches.c_str(),
		EmuFolders::Covers.c_str(), EmuFolders::GameSettings.c_str(),
		EmuFolders::UserResources.c_str(), EmuFolders::Cache.c_str(),
		EmuFolders::Textures.c_str(), EmuFolders::InputProfiles.c_str(),
		EmuFolders::Videos.c_str(), EmuFolders::DebuggerLayouts.c_str(),
		EmuFolders::DebuggerSettings.c_str()};
	for (const char* path : paths)
	{
		Error error;
		if (FileSystem::CreateDirectoryPath(path, true, &error))
			ProbeLog("Emulator directory ready: %s\n", path);
		else
			ProbeLog("Emulator directory FAILED: %s: %s\n", path, error.GetDescription().c_str());
	}
}
// (AI-assisted) RetroAchievements. Phoenix keeps its settings in memory, so the achievement settings and
// the login token live in /data/PS4SX2/retroachievements.ini, which is also the secrets layer (PCSX2 stores
// the token there itself). Only the [Achievements] section belongs in that file:
//   [Achievements]
//   Enabled = true
//   Username = <RetroAchievements user name>
//   Password = <password>        (only once: the first start logs in, saves Token and removes Password)
//   ChallengeMode = false        (hardcore mode: no save states, no slow motion)
// Needs proper testing on the console.
static INISettingsInterface* s_retroachievements_ini = nullptr;
static constexpr const char* RetroAchievementsIni = "/data/PS4SX2/retroachievements.ini";

static void ConfigureRetroAchievements(SettingsInterface& settings)
{
	INISettingsInterface* const ini = s_retroachievements_ini;
	const bool enabled = ini && ini->GetBoolValue("Achievements", "Enabled", false);
	settings.SetBoolValue("Achievements", "Enabled", enabled);
	if (!enabled)
	{
		ProbeLog("RetroAchievements: off (turn on with Enabled = true in %s)\n", RetroAchievementsIni);
		return;
	}

	const std::string username = ini->GetStringValue("Achievements", "Username", "");
	const bool hardcore = ini->GetBoolValue("Achievements", "ChallengeMode", false);
	settings.SetStringValue("Achievements", "Username", username.c_str());
	settings.SetBoolValue("Achievements", "ChallengeMode", hardcore);
	// No sound player and no in-game overlay drawing on this port yet; notifications are drawn by UIVM.cpp.
	settings.SetBoolValue("Achievements", "SoundEffects", false);
	settings.SetBoolValue("Achievements", "Overlays", false);
	settings.SetBoolValue("Achievements", "LBOverlays", false);

	const std::string password = ini->GetStringValue("Achievements", "Password", "");
	if (!password.empty())
	{
		if (username.empty())
		{
			ProbeLog("RetroAchievements: Password is set but Username is empty in %s\n", RetroAchievementsIni);
		}
		else
		{
			ProbeLog("RetroAchievements: logging in as %s ...\n", username.c_str());
			Error error;
			if (Achievements::Login(username.c_str(), password.c_str(), &error))
			{
				// Achievements::Login saved Token in this file; the password is no longer needed.
				ini->DeleteValue("Achievements", "Password");
				ini->Save();
				ProbeLog("RetroAchievements: logged in as %s, token saved, password removed from the ini\n", username.c_str());
			}
			else
			{
				ProbeLog("RetroAchievements: login failed: %s (check name, password, network and the PS4 date/time)\n",
					error.GetDescription().c_str());
			}
		}
	}

	const bool has_token = !ini->GetStringValue("Achievements", "Token", "").empty();
	ProbeLog("RetroAchievements: on for %s, hardcore %s, token %s\n", username.empty() ? "(no user name)" : username.c_str(),
		hardcore ? "on" : "off", has_token ? "present" : "missing (add Password once)");
}


// (AI-assisted) The game's own settings file (gamesettings/<SERIAL>_<CRC>.ini) by serial alone, before the VM knows the
// CRC: the first file whose name starts with "<SERIAL>_". Null when there is none or the serial is unknown.
static std::unique_ptr<INISettingsInterface> LoadGameSettingsForSerial(const std::string& serial)
{
	if (serial.empty())
		return nullptr;
	const std::string folder = EmuFolders::GameSettings;
	DIR* dir = opendir(folder.c_str());
	if (!dir)
		return nullptr;
	std::string found;
	const std::string prefix = serial + "_";
	while (const dirent* entry = readdir(dir))
	{
		const std::string name = entry->d_name;
		if (name.size() > prefix.size() + 4 && name.compare(0, prefix.size(), prefix) == 0 &&
			name.compare(name.size() - 4, 4, ".ini") == 0)
		{
			found = folder + "/" + name;
			break;
		}
	}
	closedir(dir);
	if (found.empty())
		return nullptr;
	auto ini = std::make_unique<INISettingsInterface>(found);
	if (!ini->Load())
		return nullptr;
	return ini;
}

static void* RunVM(void*)
{
	PS4ThreadAffinity::PinCurrentThread("EE", 2);
	VMHostSetCPUThread();
	PS4ThreadCPUMetrics::Sample(PS4ThreadCPUMetrics::Role::EE);
	PS4IPUProfile::s_sampling.enabled = access("/data/PS4SX2/vm-profile-ipu", F_OK) == 0 &&
	                                    access("/data/PS4SX2/vm-no-ipu-profile", F_OK) != 0;
	PS4IPUProfile::s_access_sampling.enabled = PS4IPUProfile::s_sampling.enabled;
	ProbeLog("IPU profiling: %s (sampled duration, nominal ratio 1/%u)\n",
		PS4IPUProfile::s_sampling.enabled ? "enabled by opt-in marker with inclusive access sampling 1/1024" : "disabled for performance",
		PS4IPUProfile::SAMPLE_WEIGHT);
	static MemorySettingsInterface settings_storage;
	// (AI-assisted) The secrets layer is the RetroAchievements file (see ConfigureRetroAchievements).
	static INISettingsInterface retroachievements_ini(RetroAchievementsIni);
	retroachievements_ini.Load();
	s_retroachievements_ini = &retroachievements_ini;
	auto* settings = &settings_storage;
	Host::Internal::SetBaseSettingsLayer(settings);
	Host::Internal::SetSecretsSettingsLayer(&retroachievements_ini);
	VMManager::SetDefaultSettings(*settings, true, true, false, false, false);
	// (AI-assisted) Fase 1: EE is 30-38ms bottleneck on Jaguar (Speed 48-55% in GTA/GoW FMV, GPU 1-2ms).
	// Default to mild underclock (-1 = 75% cycles) for headroom; exact cycle accuracy costs ~25%
	// EE time on this CPU. Original 100% stays via marker for sensitive titles. Needs proper testing.
	int ee_cycle_rate = -1;
	if (access("/data/PS4SX2/vm-ee-cycle-normal", F_OK) == 0)
		ee_cycle_rate = 0;
	else if (access("/data/PS4SX2/vm-ee-cycle-underclock", F_OK) == 0)
		ee_cycle_rate = -2;
	else if (access("/data/PS4SX2/vm-ee-cycle-mild", F_OK) == 0)
		ee_cycle_rate = -1;
	settings->SetIntValue("EmuCore/Speedhacks", "EECycleRate", ee_cycle_rate);
	// (AI-assisted) Fase 3-A reverted: EECycleSkip=1 gave -1.2pp on GoW FMV (32.8ms vs 31.4ms) and no gain on GTA.
	// Reverted to 0 (opt-in via /data/PS4SX2/vm-ee-cycle-skip only). Needs proper testing.
	int ee_cycle_skip = 0;
	if (access("/data/PS4SX2/vm-ee-cycle-skip", F_OK) == 0)
		ee_cycle_skip = 1;
	settings->SetIntValue("EmuCore/Speedhacks", "EECycleSkip", ee_cycle_skip);
	ProbeLog("EE cycle profile requested: rate=%d skip=%d (underclock marker=%s, mild marker=%s, normal marker=%s, skip marker=%s)\n",
		ee_cycle_rate, ee_cycle_skip,
		access("/data/PS4SX2/vm-ee-cycle-underclock", F_OK) == 0 ? "present" : "absent",
		access("/data/PS4SX2/vm-ee-cycle-mild", F_OK) == 0 ? "present" : "absent",
		access("/data/PS4SX2/vm-ee-cycle-normal", F_OK) == 0 ? "present" : "absent",
		access("/data/PS4SX2/vm-ee-cycle-skip", F_OK) == 0 ? "present" : "absent");

	// (AI-assisted) Recommended speedhacks: vuFlagHack eliminates VU1 status flag overhead,
	// IntcStat and WaitLoop bypass guest idle loops. Keep normal disc timing by default.
	// Needs proper testing per game.
	settings->SetBoolValue("EmuCore/Speedhacks", "vuFlagHack", true);
	settings->SetBoolValue("EmuCore/Speedhacks", "IntcStat", true);
	settings->SetBoolValue("EmuCore/Speedhacks", "WaitLoop", true);
	const bool fast_cdvd = access("/data/PS4SX2/vm-fast-cdvd", F_OK) == 0 &&
	                       access("/data/PS4SX2/vm-no-fast-cdvd", F_OK) != 0;
	settings->SetBoolValue("EmuCore/Speedhacks", "fastCDVD", fast_cdvd);
	ProbeLog("CDVD timing: %s\n", fast_cdvd ? "accelerated by opt-in marker" : "normal (compatibility default)");
	// (AI-assisted) Let the backend choose the compiled renderer; on this PS4 build that is Vulkan.
	settings->SetIntValue("EmuCore/GS", "Renderer", static_cast<int>(GSRendererType::VK));
	settings->SetFloatValue("EmuCore/GS", "upscale_multiplier", 1.0f);
	const bool disable_shader_cache = access("/data/PS4SX2/vm-no-shader-cache", F_OK) == 0;
	settings->SetBoolValue("EmuCore/GS", "DisableShaderCache", disable_shader_cache);
	settings->SetBoolValue("EmuCore/GS", "HWSpinGPUForReadbacks", false);
	settings->SetBoolValue("EmuCore/GS", "HWSpinCPUForReadbacks", false);
	// (AI-assisted) Hardware palette conversion, frame preloading, and partial invalidation bypass
	// reduce CPU stalls in 1x/2x upscale; needs proper testing.
	settings->SetBoolValue("EmuCore/GS", "paltex", true);
	settings->SetBoolValue("EmuCore/GS", "preload_frame_with_gs_data", true);
	// (AI-assisted) Let per-game GameDB HW fixes apply (autoFlush, halfPixelOffset, etc) to fix
	// shadows/post-processing without forcing manual overrides. GTA SA (SLUS-20946) needs
	// autoFlush=1 + halfPixelOffset=5. DisablePartialInvalidation=true stays as PS4 perf
	// default when GameDB has no entry. Needs proper testing across titles.
	settings->SetBoolValue("EmuCore/GS", "UserHacks", false);
	settings->SetBoolValue("EmuCore/GS", "UserHacks_DisablePartialInvalidation", true);
	// (AI-assisted) Triple VideoOut (ImageCount=3) with VsyncQueueSize=3 queues 2 extra frames
	// and can show stale buffers as ghosting. Use 2 (upstream default) to reduce latency
	// and present stalls; vsyncq was 0..1 in baseline. Needs proper testing.
	settings->SetIntValue("EmuCore/GS", "VsyncQueueSize", 2);
	// (AI-assisted) Skip the PS2 BIOS animation and fast-forward only the
	// emulator's boot phase. The game's own logos and loading still run normally.
	bool fast_boot = access("/data/PS4SX2/vm-no-fast-boot", F_OK) != 0;
	settings->SetBoolValue("EmuCore", "EnableFastBoot", fast_boot);
	settings->SetBoolValue("EmuCore", "EnableFastBootFastForward", fast_boot);
	settings->SetBoolValue("EmuCore", "EnablePINE", false);
	settings->SetBoolValue("EmuCore", "EnableThreadPinning", false);
	// (AI-assisted) Respect the PS4 build option; release scripts enable MTVU.
#if defined(PCSX2_PS4_VM_BOOT_MTVU)
	settings->SetBoolValue("EmuCore/Speedhacks", "vuThread", true);
#else
	settings->SetBoolValue("EmuCore/Speedhacks", "vuThread", false);
#endif
#if defined(PCSX2_PS4_VM_BOOT_JIT)
	settings->SetBoolValue("EmuCore/CPU/Recompiler", "EnableEE", true);
	settings->SetBoolValue("EmuCore/CPU/Recompiler", "EnableIOP", true);
	settings->SetBoolValue("EmuCore/CPU/Recompiler", "EnableVU0", true);
	settings->SetBoolValue("EmuCore/CPU/Recompiler", "EnableVU1", true);
#if defined(PCSX2_PS4_VM_BOOT_FASTMEM)
	// (AI-assisted) Fastmem is compiled in for performance, but keep a
	// console-side escape hatch for page-fault diagnosis. The marker must be
	// checked before CPUThreadInitialize creates the VTLB mappings.
	const bool fastmem_disabled_by_marker = access("/data/PS4SX2/vm-no-fastmem", F_OK) == 0;
	settings->SetBoolValue("EmuCore/CPU/Recompiler", "EnableFastmem", !fastmem_disabled_by_marker);
	ProbeLog("Fastmem runtime override: %s\n",
		fastmem_disabled_by_marker ? "disabled by /data/PS4SX2/vm-no-fastmem" : "enabled");
#else
	settings->SetBoolValue("EmuCore/CPU/Recompiler", "EnableFastmem", false);
#endif
#endif
	ConfigureRetroAchievements(*settings);
	// (AI-assisted) Both library and VM poll scePad directly on PS4.
	settings->SetBoolValue("InputSources", "SDL", false);
	// (AI-assisted) The Orbis Cubeb slot routes to native PS4 AudioOut.
	const bool audio_enabled = access("/data/PS4SX2/vm-no-audio", F_OK) != 0;
	settings->SetStringValue("SPU2/Output", "Backend", audio_enabled ? "Cubeb" : "Null");
	settings->SetStringValue("SPU2/Output", "SyncMode", "TimeStretch");
	// (AI-assisted) Longer sequences suit slowed audio and need fewer overlap
	// searches. Leave enough queued audio for the resulting larger bursts.
	// Needs proper testing with speech, transitions and pause on the console.
	// (AI-assisted) Optimize audio buffer and time-stretching window for PS4.
	// 70 ms buffer with 35 ms sequences avoids audio buffer underruns (input_short)
	// while keeping speech and sound effects responsive and glitch-free.
	// Needs proper testing across games on the console.
	const bool legacy_audio = access("/data/PS4SX2/vm-audio-legacy-stretch", F_OK) == 0;
	settings->SetIntValue("SPU2/Output", "BufferMS", legacy_audio ? 50 : 70);
	settings->SetIntValue("SPU2/Output", "StretchSequenceLengthMS", legacy_audio ? 30 : 35);
	settings->SetIntValue("SPU2/Output", "StretchSeekWindowMS", legacy_audio ? 20 : 15);
	settings->SetIntValue("SPU2/Output", "StretchOverlapMS", legacy_audio ? 10 : 8);
	settings->SetBoolValue("SPU2/Output", "StretchUseQuickSeek", false);
	settings->SetIntValue("SPU2/Output", "StandardVolume", 100);
	settings->SetBoolValue("SPU2/Output", "OutputMuted", false);
	ProbeLog("PS4 audio configuration: %s (stereo PCM16 48 kHz, main port, explicit 0 dB; disable with /data/PS4SX2/vm-no-audio)\n",
		audio_enabled ? "native AudioOut with TimeStretch" : "Null by marker");
	// (AI-assisted) Experimental switches on the Settings page; the marker files give their defaults.
	// SMC page protection is on by default since the PKG-25 tests (GoW II, PoP WW, Spider-Man 2,
	// 24: The Game stable and faster); /data/PS4SX2/vm-no-page-smc or the Settings page turns it off.
	settings->SetBoolValue("PS4SX2", "PageSMC", access("/data/PS4SX2/vm-no-page-smc", F_OK) != 0);
	settings->SetBoolValue("PS4SX2", "GSTuning", access("/data/PS4SX2/vm-gs-tuning", F_OK) == 0);
	// PS5SX2 build 187 (emu-core-8): constant-address loads/stores without push/pop; on by default,
	// /data/PS4SX2/vm-rec-vtlb-pushpop or the Settings page brings the old sequences back.
	settings->SetBoolValue("PS4SX2", "RecConstFast", access("/data/PS4SX2/vm-rec-vtlb-pushpop", F_OK) != 0);
	settings->SetBoolValue("PS4SX2", "FastAudio", true); // (AI-assisted) block mixing + stretch thread
	settings->SetBoolValue("PS4SX2", "SoundThread", true); // (AI-assisted) the blocks on a helper core
	settings->SetBoolValue("PS4SX2", "GSClearBlocks", true); // (AI-assisted) PS5SX2 b64c022
	settings->SetBoolValue("PS4SX2", "VifDynarec", true); // (AI-assisted) on since PKG-52 (GoW II gameplay +6%)
	// Library cover style (Settings > LIBRARY): 0 = flat, 1 = 3D.
	settings->SetIntValue("PS4SX2", "CoverStyle", 0);
	// (AI-assisted) Settings > Theme: stage, index, crossbar or classic (MenuThemes.h).
	settings->SetStringValue("PS4SX2", "Theme", PS4Theme::DefaultName);
	// (AI-assisted) Settings > Start-up film and Loading bar (GameMenu.cpp). Both are only shown, nothing waits for them.
	settings->SetBoolValue("PS4SX2", "StartupFilm", true);
	settings->SetBoolValue("PS4SX2", "LoadingBar", true);
	// (AI-assisted) Values chosen on the Settings page (/data/PS4SX2/settings.ini) replace the
	// defaults and marker files above. Per-game files still override both.
	PS4Settings::ApplyGlobal(*settings);
	PrepareEmulatorFolders(*settings);
	PS4GSProfile::enabled = access("/data/PS4SX2/vm-profile-gs", F_OK) == 0 &&
	                        access("/data/PS4SX2/vm-no-gs-profile", F_OK) != 0;
	ProbeLog("GS profiling: %s (hot calls sampled 1/64; inclusive wall time)\n",
		PS4GSProfile::enabled ? "enabled by opt-in marker" : "disabled for performance");
	ProbeLog("VM configuration: observation=unlimited renderer=vulkan mtvu=%s fastmem-build=%s shader_cache=%s directory=%s\n",
#if defined(PCSX2_PS4_VM_BOOT_MTVU)
		"on",
#else
		"off",
#endif
#if defined(PCSX2_PS4_VM_BOOT_FASTMEM)
		"on",
#else
		"off",
#endif
		disable_shader_cache ? "disabled by marker" : "enabled", EmuFolders::Cache.c_str());
	if (!vu1Thread.IsOpen())
	{
		// (AI-assisted) Before CPUThreadInitialize, which starts the VU1 thread and with it the thread that unpacks ahead.
		PS4UnpackAhead::s_on = access("/data/PS4SX2/vm-no-unpack-ahead", F_OK) != 0;
		PS4KickCopy::s_on = access("/data/PS4SX2/vm-no-vu-kick-stream", F_OK) != 0;
		unsigned batches = PS4UnpackAhead::MAX_BATCHES, sleep_us = 100;
		if (std::FILE* const file = std::fopen("/data/PS4SX2/vm-unpack-ahead", "rb"))
		{
			if (std::fscanf(file, "%u %u", &batches, &sleep_us) != 2 || batches < 2 || batches > PS4UnpackAhead::MAX_BATCHES || sleep_us < 1 || sleep_us > 10000)
				batches = PS4UnpackAhead::MAX_BATCHES, sleep_us = 100;
			std::fclose(file);
		}
		PS4UnpackAhead::s_batches = batches;
		PS4UnpackAhead::s_sleep_us = sleep_us;
	}
	ProbeLog("STAGE: CPUThreadInitialize (real VM, JIT, optional user disc)\n");
	PS4Telemetry::Stage("cpu-init");
	if (!VMManager::Internal::CPUThreadInitialize())
	{
		ProbeLog("CPUThreadInitialize FAILED\n");
		PS4Telemetry::Stage("cpu-init-failed");
		return nullptr;
	}
	ProbeLog("VM settings loaded: MTVU=%s Fastmem=%s; awaiting initial VTLB mappings\n",
		EmuConfig.Speedhacks.vuThread ? "on" : "off",
		EmuConfig.Cpu.Recompiler.EnableFastmem ? "on" : "off");
	ProbeLog("VM runtime EE cycle profile: rate=%d skip=%u\n",
		static_cast<int>(EmuConfig.Speedhacks.EECycleRate),
		static_cast<unsigned>(EmuConfig.Speedhacks.EECycleSkip));
	VMBootParameters boot{};
	GamePlatform platform = GamePlatform::Unknown;
	g_ps4_ipu_csc_reuse = access("/data/PS4SX2/vm-no-ipu-csc-reuse", F_OK) != 0;
	ProbeLog("IPU CSC output reuse: %s (partial FIFO drain; timing unchanged)\n",
		g_ps4_ipu_csc_reuse ? "enabled" : "disabled by marker");
	g_ps4_ipu0_burst = access("/data/PS4SX2/vm-no-ipu-burst", F_OK) != 0;
	ProbeLog("IPU output burst: %s (up to 32 FIFO fills per DMA event, cycles preserved; disable with /data/PS4SX2/vm-no-ipu-burst)\n",
		g_ps4_ipu0_burst ? "enabled" : "disabled by marker");
	{
		// (AI-assisted) Skips of the EE's waiting (WaitSkipPS4.h), each with its own marker to switch it off.
		const auto on = [](const char* marker) { return access(marker, F_OK) != 0; };
		PS4WaitSkip::s_on.status_events = on("/data/PS4SX2/vm-no-status-skip");
		PS4WaitSkip::s_on.vif1_wait = on("/data/PS4SX2/vm-no-vif1-wait");
		PS4WaitSkip::s_on.ipu_wait = on("/data/PS4SX2/vm-no-ipu-wait");
		PS4WaitSkip::s_on.idle_threads = on("/data/PS4SX2/vm-no-idle-skip");
		PS4WaitSkip::s_on.vif1_run = on("/data/PS4SX2/vm-no-vif1-run");
		PS4WaitSkip::s_on.vu_data_kicks = on("/data/PS4SX2/vm-no-vu-kick-skip");
		g_orbis_vif_fast.store(on("/data/PS4SX2/vm-no-vif-fast") ? 1 : 0, std::memory_order_relaxed);
		PS4WaitSkip::s_on.vif1_packets = on("/data/PS4SX2/vm-no-vif1-packets");
		PS4WaitSkip::s_on.vu_entry_cache = on("/data/PS4SX2/vm-no-vu-entry-cache");
		PS4WaitSkip::s_on.light_events = on("/data/PS4SX2/vm-no-light-events");
		PS4WaitSkip::s_on.vu0_short = on("/data/PS4SX2/vm-no-vu0-short");
		PS4WaitSkip::s_on.iop_idle = on("/data/PS4SX2/vm-no-iop-idle");
		PS4WaitSkip::s_on.call_returns = on("/data/PS4SX2/vm-no-call-returns");
		PS4WaitSkip::s_on.vu1_reg_reads = on("/data/PS4SX2/vm-no-vu1-reg-reads");
		PS4LateReadBack::s_on = on("/data/PS4SX2/vm-no-late-read-back");
		PS4VuFlags::s_on = on("/data/PS4SX2/vm-no-flag-check");
		PS4VuFlags::s_exits = on("/data/PS4SX2/vm-no-exit-flags");
		PS4VuBlocks::s_on.cold_exits = on("/data/PS4SX2/vm-no-vu-cold-exits");
		PS4VuBlocks::s_on.flag_moves = on("/data/PS4SX2/vm-no-vu-flag-moves");
		PS4VuBlocks::s_on.near_jumps = on("/data/PS4SX2/vm-no-vu-near-jumps");
		PS4VuBlocks::s_on.short_clear = on("/data/PS4SX2/vm-no-vu-short-clear");
		PS4VuBlocks::s_apart = PS4VuBlocks::s_inside = PS4VuBlocks::s_jumps = 0;
		PS4VuCalc::s_on.min_max = on("/data/PS4SX2/vm-no-vu-min-max");
		PS4VuCalc::s_on.mem_base = on("/data/PS4SX2/vm-no-vu-mem-base");
		PS4VuCalc::s_on.copy_fold = on("/data/PS4SX2/vm-no-vu-copy-fold");
		PS4VuCalc::s_on.short_tests = on("/data/PS4SX2/vm-no-vu-short-tests");
		PS4MacroFlags::Start(on("/data/PS4SX2/vm-no-macro-flag-check"));
		PS4StripKick::s_on = on("/data/PS4SX2/vm-no-gs-strips");
		PS4GSClear::s_way = !on("/data/PS4SX2/vm-gs-clear-look") ? PS4GSClear::Way::Look :
			on("/data/PS4SX2/vm-no-gs-stream-clears") ? PS4GSClear::Way::Stream : PS4GSClear::Way::Usual;
		PS4StripKick::s_more = PS4StripKick::s_on && on("/data/PS4SX2/vm-no-gs-more-strips");
		PS4StripKick::s_once = on("/data/PS4SX2/vm-no-gs-vertex-once");
		PS4GSPages::s_on = PS4GSClear::s_way != PS4GSClear::Way::Usual && on("/data/PS4SX2/vm-no-gs-clear-skip");
		PS4VifLookup::s_on = on("/data/PS4SX2/vm-no-vif-lookup");
		PS4VuFlags::s_scans = PS4VuFlags::s_programs = PS4VuFlags::s_without = PS4VuFlags::s_branches = PS4VuFlags::s_later = 0;
		// The ring to the VU1 thread: 16 MB, so each lap writes memory that has left the caches long ago. To try a
		// smaller one: a file vm-vu-ring-kb with the size in KB (256 to 16384); vm-ring-prefetch asks for its lines early.
		unsigned ring_kb = 16384;
		if (std::FILE* const file = std::fopen("/data/PS4SX2/vm-vu-ring-kb", "rb"))
		{
			if (std::fscanf(file, "%u", &ring_kb) != 1 || ring_kb < 256 || ring_kb > 16384)
				ring_kb = 16384;
			std::fclose(file);
		}
		g_orbis_mtvu_ring_kb.store(ring_kb, std::memory_order_relaxed);
		g_orbis_pfw.store(on("/data/PS4SX2/vm-ring-prefetch") ? 0 : 1, std::memory_order_relaxed);
		PS4WaitSkip::s_count = {};
		PS4WaitSkip::s_ipu = {};
		PS4WaitSkip::s_threads = {};
		PS4WaitSkip::s_vif1_run = {};
		ProbeLog("EE waiting: status_events=%s vif1_wait=%s ipu_wait=%s idle_threads=%s (disable with /data/PS4SX2/vm-no-status-skip, vm-no-vif1-wait, vm-no-ipu-wait, vm-no-idle-skip)\n",
			PS4WaitSkip::s_on.status_events ? "on" : "off", PS4WaitSkip::s_on.vif1_wait ? "on" : "off",
			PS4WaitSkip::s_on.ipu_wait ? "on" : "off", PS4WaitSkip::s_on.idle_threads ? "on" : "off");
		ProbeLog("VIF1 packets: vif1_run=%s vu_data_kicks=%s vif_fast=%s (disable with /data/PS4SX2/vm-no-vif1-run, vm-no-vu-kick-skip, vm-no-vif-fast)\n",
			PS4WaitSkip::s_on.vif1_run ? "on" : "off", PS4WaitSkip::s_on.vu_data_kicks ? "on" : "off",
			g_orbis_vif_fast.load(std::memory_order_relaxed) ? "on" : "off");
		ProbeLog("VIF1 simple packets: vif1_packets=%s ring_kb=%u ring_prefetch=%s (disable with /data/PS4SX2/vm-no-vif1-packets; try vm-vu-ring-kb, vm-ring-prefetch)\n",
			PS4WaitSkip::s_on.vif1_packets ? "on" : "off", static_cast<unsigned>(g_orbis_mtvu_ring_kb.load(std::memory_order_relaxed)),
			g_orbis_pfw.load(std::memory_order_relaxed) ? "on" : "off");
		ProbeLog("VU programs: vu_entry_cache=%s (disable with /data/PS4SX2/vm-no-vu-entry-cache)\n", PS4WaitSkip::s_on.vu_entry_cache ? "on" : "off");
		ProbeLog("EE events: light_events=%s (disable with /data/PS4SX2/vm-no-light-events)\n", PS4WaitSkip::s_on.light_events ? "on" : "off");
		ProbeLog("Shorter turns: vu0_short=%s iop_idle=%s (disable with /data/PS4SX2/vm-no-vu0-short, vm-no-iop-idle)\n",
			PS4WaitSkip::s_on.vu0_short ? "on" : "off", PS4WaitSkip::s_on.iop_idle ? "on" : "off");
		ProbeLog("EE calls: call_returns=%s (disable with /data/PS4SX2/vm-no-call-returns)\n", PS4WaitSkip::s_on.call_returns ? "on" : "off");
		ProbeLog("VU1 registers: vu1_reg_reads=%s (disable with /data/PS4SX2/vm-no-vu1-reg-reads)\n", PS4WaitSkip::s_on.vu1_reg_reads ? "on" : "off");
		ProbeLog("Small pictures read back: late_read_back=%s (disable with /data/PS4SX2/vm-no-late-read-back)\n", PS4LateReadBack::s_on ? "on" : "off");
		ProbeLog("VU1 status flags: only_when_read=%s (disable with /data/PS4SX2/vm-no-flag-check)\n", PS4VuFlags::s_on ? "on" : "off");
		ProbeLog("VU1 flags per exit: only_where_needed=%s (disable with /data/PS4SX2/vm-no-exit-flags)\n", PS4VuFlags::s_exits ? "on" : "off");
		ProbeLog("VU blocks: cold_exits=%s flag_moves=%s near_jumps=%s short_clear=%s (disable with /data/PS4SX2/vm-no-vu-cold-exits, -flag-moves, -near-jumps, -short-clear)\n",
			PS4VuBlocks::s_on.cold_exits ? "on" : "off", PS4VuBlocks::s_on.flag_moves ? "on" : "off", PS4VuBlocks::s_on.near_jumps ? "on" : "off",
			PS4VuBlocks::s_on.short_clear ? "on" : "off");
		ProbeLog("VU calculations: min_max=%s mem_base=%s copy_fold=%s short_tests=%s (disable with /data/PS4SX2/vm-no-vu-min-max, -mem-base, -copy-fold, -short-tests)\n",
			PS4VuCalc::s_on.min_max ? "on" : "off", PS4VuCalc::s_on.mem_base ? "on" : "off", PS4VuCalc::s_on.copy_fold ? "on" : "off",
			PS4VuCalc::s_on.short_tests ? "on" : "off");
		ProbeLog("VU0 flags of EE calculations: ee_flags_when_read=%s (disable with /data/PS4SX2/vm-no-macro-flag-check)\n", PS4MacroFlags::s_on ? "on" : "off");
		ProbeLog("GS thread: gs_strips=%s gs_stream_clears=%s gs_clear_look=%s (disable with /data/PS4SX2/vm-no-gs-strips, vm-no-gs-stream-clears; vm-gs-clear-look to try)\n",
			PS4StripKick::s_on ? "on" : "off", PS4GSClear::s_way != PS4GSClear::Way::Usual ? "on" : "off", PS4GSClear::s_way == PS4GSClear::Way::Look ? "on" : "off");
		ProbeLog("GS thread, more: more_strips=%s vertex_once=%s clear_skip=%s vif_lookup=%s (disable with /data/PS4SX2/vm-no-gs-more-strips, vm-no-gs-vertex-once, vm-no-gs-clear-skip, vm-no-vif-lookup)\n",
			PS4StripKick::s_more ? "on" : "off", PS4StripKick::s_once ? "on" : "off", PS4GSPages::s_on ? "on" : "off", PS4VifLookup::s_on ? "on" : "off");
		ProbeLog("VU1 thread: unpack_ahead=%s batches=%u sleep_us=%u kick_stream=%s (disable with /data/PS4SX2/vm-no-unpack-ahead, vm-no-vu-kick-stream; vm-unpack-ahead to try)\n",
			PS4UnpackAhead::s_on ? "on" : "off", static_cast<unsigned>(PS4UnpackAhead::s_batches), static_cast<unsigned>(PS4UnpackAhead::s_sleep_us),
			PS4KickCopy::s_on ? "on" : "off");
	}
#if defined(PCSX2_PS4_VM_BOOT_JIT)
	g_ps4_vtlb_register_cache = access("/data/PS4SX2/vm-no-vtlb-register-cache", F_OK) != 0;
	ProbeLog("VTLB scalar read register cache: %s (device handlers retained; Fastmem unchanged)\n",
		g_ps4_vtlb_register_cache ? "enabled" : "disabled by marker");
	g_ps4_vtlb_bulk_register_cache = g_ps4_vtlb_register_cache &&
	                                 access("/data/PS4SX2/vm-no-vtlb-bulk-cache", F_OK) != 0;
	g_ps4_vtlb_cached_quad_reads = g_ps4_vtlb_cached_writes = 0;
	ProbeLog("VTLB quad read/store register cache: %s (disable with /data/PS4SX2/vm-no-vtlb-bulk-cache)\n",
		g_ps4_vtlb_bulk_register_cache ? "enabled (default since v0.87)" : "disabled by marker");
	// (AI-assisted) Fase 3-B REVERTED 2026-10-12: SMC skip default ON broke GTA SLUS-20946
	// (Unknown SPECIAL 00000001 at 00eaa1c4, Trap 00eaa1d4, stuck at 8000fe74 100% unavailable).
	// GoW gained +18pp but GTA unbootable -> revert to exact SMC. Opt-in via /data/PS4SX2/vm-skip-smc. Needs proper testing.
	g_ps4_skip_smc_checks = access("/data/PS4SX2/vm-skip-smc", F_OK) == 0;
	ProbeLog("EE JIT manual SMC validation: %s (%s)\n",
		g_ps4_skip_smc_checks ? "relaxed (skip per-block checks, manual protection only)" : "enabled for all games (exact block checks)",
		g_ps4_skip_smc_checks ? "enabled by /data/PS4SX2/vm-skip-smc" : "exact (reverted Fase 3-B)");
	g_ps4_page_smc = access("/data/PS4SX2/vm-page-smc", F_OK) == 0;
	ProbeLog("EE JIT page write-protection SMC: %s\n",
		g_ps4_page_smc ? "enabled by /data/PS4SX2/vm-page-smc (unwritten code pages skip checks)" : "disabled (all pages manual)");
	// (AI-assisted) Exact SMC mode must inspect code on every loop iteration.
	g_ps4_bytecopy_fusion = g_ps4_skip_smc_checks && access("/data/PS4SX2/vm-no-bytecopy-fusion", F_OK) != 0;
	g_ps4_bytecopy_blocks = g_ps4_bytecopy_runs = g_ps4_bytecopy_bytes = 0;
	g_ps4_bytecopy_short = g_ps4_bytecopy_deadline = g_ps4_bytecopy_mapping = g_ps4_bytecopy_state = g_ps4_bytecopy_scratch = 0;
	g_ps4_bytecopy_last_source = g_ps4_bytecopy_last_destination = 0;
	ProbeLog("EE byte-copy fusion: %s (disable with /data/PS4SX2/vm-no-bytecopy-fusion)\n",
		g_ps4_bytecopy_fusion ? "enabled with inline deadline gate, mapped RAM batches and native fallback" : "disabled by marker or exact SMC checks");
#endif
	// (AI-assisted) This process has never initialized Piglet. The recovery
	// selector and the VM share only the Vulkan backend on the GS thread.
	if (s_use_vulkan_selector)
	{
		ProbeLog("STAGE: Vulkan game library\n");
		if (!PS4GameMenu::Select(s_pad, s_selected_game, platform))
		{
			ProbeLog("Vulkan selector ended without a selection\n");
			VMManager::Internal::CPUThreadShutdown();
			return nullptr;
		}
	}
	// (AI-assisted) The Settings page may have changed fast boot while the library was open.
	fast_boot = settings->GetBoolValue("EmuCore", "EnableFastBoot", fast_boot);
	settings->SetBoolValue("EmuCore", "EnableFastBootFastForward", fast_boot);
	// (AI-assisted) Experimental switches from the Settings page (upstream PRs #19 and #7). Both are
	// read here, before the VM starts; needs proper testing on the console.
	// (AI-assisted) A game's own value (its gamesettings file, set via Options > Game settings) goes before the global
	// one. The file is found by serial: the CRC is not known before the game boots.
	std::unique_ptr<INISettingsInterface> game_experimental = LoadGameSettingsForSerial(PS4GameMenu::SelectedSerial());
	const auto experimental = [&](const char* key, bool fallback) {
		bool value = settings->GetBoolValue("PS4SX2", key, fallback);
		if (game_experimental && game_experimental->ContainsValue("PS4SX2", key))
		{
			value = game_experimental->GetBoolValue("PS4SX2", key, value);
			ProbeLog("Experimental: %s = %s for this game (%s)\n", key, value ? "on" : "off", game_experimental->GetFileName().c_str());
		}
		return value;
	};
#if defined(PCSX2_PS4_VM_BOOT_JIT)
	g_ps4_page_smc = experimental("PageSMC", g_ps4_page_smc);
	g_orbis_vtlb_pushpop = !experimental("RecConstFast", true);
	newVifDynaRec = experimental("VifDynarec", true);
#endif
	g_ps4_gs_clear_pixels = !experimental("GSClearBlocks", true);
	g_ps4_spu2_fast = experimental("FastAudio", true);
	PS4SoundThread::enabled = experimental("SoundThread", true);
	ProbeLog("Experimental: fast audio=%s sound on its own core=%s\n", g_ps4_spu2_fast ? "on" : "off", PS4SoundThread::enabled ? "on" : "off");
	g_ps4_gs_tuning = experimental("GSTuning", false);
	if (g_ps4_gs_tuning)
	{
		// Keep paltex/frame preloading/partial invalidation through MaskUserHacks(); GameDB still
		// chooses palette conversion per title.
		settings->SetBoolValue("EmuCore/GS", "UserHacks", true);
		settings->SetBoolValue("EmuCore/GS", "paltex", false);
	}
	ProbeLog("Experimental: SMC page protection=%s, GS tuning (PR #7)=%s, fast EE constant loads=%s\n",
#if defined(PCSX2_PS4_VM_BOOT_JIT)
		g_ps4_page_smc ? "on" : "off",
#else
		"n/a",
#endif
		g_ps4_gs_tuning ? "on" : "off",
#if defined(PCSX2_PS4_VM_BOOT_JIT)
		g_orbis_vtlb_pushpop ? "off" : "on");
#else
		"n/a");
#endif
	ProbeLog("Experimental: fast GS memory clears=%s, VIF dynarec=%s\n", g_ps4_gs_clear_pixels ? "off" : "on",
#if defined(PCSX2_PS4_VM_BOOT_JIT)
		newVifDynaRec ? "on" : "off");
#else
		"n/a");
#endif
	if (platform == GamePlatform::PS1)
	{
		// (AI-assisted) PS1DRV takes over the EE after the BIOS. Do not carry the
		// experimental PS2 FMV shortcuts into its boot/code replacement sequence.
		// This compatibility profile needs proper testing on the console.
		fast_boot = false;
		settings->SetBoolValue("EmuCore", "EnableFastBoot", false);
		settings->SetBoolValue("EmuCore", "EnableFastBootFastForward", false);
		settings->SetBoolValue("EmuCore/Speedhacks", "fastCDVD", false);
		// Restore the core's conservative idle-loop detection. Keep the port's
		// wider loop rule disabled for PS1, and retain exact code validation.
		settings->SetBoolValue("EmuCore/Speedhacks", "WaitLoop", true);
		settings->SetBoolValue("EmuCore/Speedhacks", "IntcStat", false);
		settings->SetBoolValue("EmuCore/Speedhacks", "vuThread", false);
		settings->SetIntValue("EmuCore/Speedhacks", "EECycleRate", 0);
		settings->SetIntValue("EmuCore/Speedhacks", "EECycleSkip", 0);
#if defined(PCSX2_PS4_VM_BOOT_JIT)
		g_ps4_skip_smc_checks = false;
		g_ps4_page_smc = false;
		g_orbis_vtlb_pushpop = true;
		g_ps4_bytecopy_fusion = false;
		g_ps4_vtlb_register_cache = false;
		g_ps4_vtlb_bulk_register_cache = false;
		g_orbis_waitloop_ext.store(0, std::memory_order_relaxed);
#endif
		// Still before VM reset and the first guest instruction. Updating the base
		// layer also preserves the profile when menu settings are reapplied later.
		VMManager::ApplySettings();
		ProbeLog("PS1 compatibility profile: full BIOS boot; exact SMC checks; byte-copy fusion and VTLB register caches OFF; WaitLoop=upstream; IntcStat/fastCDVD/MTVU OFF; EE rate=0 skip=0\n");
	}
	boot.filename = s_selected_game;
	PS4Remote::SetGame(boot.filename);
	ProbeLog("Session archive: platform marker saved=%d platform=%s\n",
		PS4SessionLogs::MarkGame(platform) ? 1 : 0,
		platform == GamePlatform::PS1 ? "PS1" : platform == GamePlatform::PS2 ? "PS2" : "Other");
	PS4Telemetry::GameSelect(boot.filename.c_str(),
		platform == GamePlatform::PS1 ? "PS1" : platform == GamePlatform::PS2 ? "PS2" : "Other");
	PS4Telemetry::Stage(boot.filename.empty() ? "game-bios" : "game-selected");
	if (s_use_vulkan_selector)
		PS4GameMenu::ShowLoading(24, boot.filename.empty() ? "Preparing PS2 BIOS..." :
			boot.filename == PS4Disc::DevicePath ? "Opening physical DVD..." : "Mounting game image...");
	ProbeLog("Disc selection: library returned %s\n", boot.filename.empty() ? "BIOS (no disc)" : boot.filename.c_str());
	if (boot.filename.empty())
	{
		boot.source_type = CDVD_SourceType::NoDisc;
		ProbeLog("Disc selection: BIOS without a disc selected in menu.\n");
	}
	else
	{
		boot.source_type = boot.filename == PS4Disc::DevicePath ? CDVD_SourceType::Disc : CDVD_SourceType::Iso;
		ProbeLog("Disc selection: mounting %s\n", boot.filename.c_str());
	}
	boot.fast_boot = fast_boot;
	ProbeLog("Fast boot: %s (PS1 always uses full BIOS boot; PS2: Settings page or /data/PS4SX2/vm-no-fast-boot)\n", fast_boot ? "enabled" : "disabled");
	Error error;
	if (s_use_vulkan_selector)
		PS4GameMenu::ShowLoading(45, "Initializing virtual machine...");
	ProbeLog("STAGE: VMManager::Initialize\n");
	PS4Telemetry::Stage("vm-init");
	const auto result = VMManager::Initialize(boot, &error);
	if (result == VMBootResult::StartupSuccess)
	{
		if (s_use_vulkan_selector)
			PS4GameMenu::ShowLoading(92, "Starting PlayStation 2...");
		ProbeLog("VM runtime Fastmem=%s (after initial VTLB mappings)\n",
			EmuConfig.Cpu.Recompiler.EnableFastmem ? "on" : "off");
		ProbeLog("VM initialized: executing BIOS; no probe MMIO shadows\n");
		PS4Telemetry::Stage("vm-running");
		// (AI-assisted) A DS4 has no dedicated analog-mode switch; start the emulated DS2 in analog mode.
		Pad::SetControllerState(0, PadDualshock2::Inputs::PAD_ANALOG, 1.0f);
		Pad::SetControllerState(0, PadDualshock2::Inputs::PAD_ANALOG, 0.0f);
		ProbeLog("Controller: DualShock 2 analog mode enabled; both sticks and analog triggers forwarded.\n");
		s_verbose_diag = access("/data/PS4SX2/vm-verbose-log", F_OK) == 0;
		ProbeLog("Verbose diagnostics: %s (single marker /data/PS4SX2/vm-verbose-log forces 1s heartbeat, TimedWaitGS, and GS/EE hotspot sampling)\n",
			s_verbose_diag ? "ENABLED" : "disabled");
		s_run_timer.Reset();
		const bool hotspot_marker = access("/data/PS4SX2/vm-ee-hotspots", F_OK) == 0 && access("/data/PS4SX2/vm-no-ee-hotspots", F_OK) != 0;
		PS4EEHotspots::Reset(hotspot_marker || s_verbose_diag);
		ProbeLog("EE hotspots: %s; event and IPU-call frequencies, not CPU-time shares (disable with /data/PS4SX2/vm-no-ee-hotspots)\n",
			PS4EEHotspots::enabled ? "enabled" : "disabled");
#if defined(PCSX2_PS4_VM_EE_BLOCK_PROFILE)
		PS4EEHotspots::ResetBlockSampling(true);
		ProbeLog("EE JIT block sampling: enabled by diagnostic build; randomized interval 2048-4095 block entries\n");
#else
		PS4EEHotspots::ResetBlockSampling(hotspot_marker || s_verbose_diag);
		ProbeLog("EE JIT block sampling: %s\n", (hotspot_marker || s_verbose_diag) ? "enabled (verbose forces on)" : "disabled in performance build");
#endif
		PS4EEEventProfile::s_sampling = {};
		// (AI-assisted) Keep deep profiling opt-in: PS1 can reach over a million
		// event polls per second. Normal FPS/CPU metrics and heartbeat stay active.
		const bool performance_profile = access("/data/PS4SX2/vm-profile-perf", F_OK) == 0 &&
		                                 access("/data/PS4SX2/vm-no-perf-profile", F_OK) != 0;
		PS4WorkerProfile::enabled.store(performance_profile, std::memory_order_relaxed);
		PS4IOPProfile::s_state.enabled = access("/data/PS4SX2/vm-profile-iop", F_OK) == 0; // (AI-assisted)
		ProbeLog("IOP profile: %s\n", PS4IOPProfile::s_state.enabled ? "on (marker vm-profile-iop)" : "off");
		PS4EEEventProfile::s_sampling.enabled = ((performance_profile || access("/data/PS4SX2/vm-profile-ee", F_OK) == 0) && access("/data/PS4SX2/vm-no-ee-profile", F_OK) != 0) || s_verbose_diag;
		PS4EEEventProfile::s_sampling.gaps_only = false;
		PS4EEEventProfile::s_sampling.gap_observer = PS4EEEventProfile::RecordGap;
		ProbeLog("Performance diagnosis: workers=%d EE_phases=%d sample_ratio=1/1024; opt-in with /data/PS4SX2/vm-profile-perf\n",
			performance_profile ? 1 : 0, PS4EEEventProfile::s_sampling.enabled ? 1 : 0);
		// (AI-assisted) Verbose also forces GS profiling on. Needs proper testing on console overhead.
		PS4GSProfile::enabled = (access("/data/PS4SX2/vm-profile-gs", F_OK) == 0 && access("/data/PS4SX2/vm-no-gs-profile", F_OK) != 0) || s_verbose_diag;
		ProbeLog("GS profiling: %s (verbose forces 1/64 sampling when vm-verbose-log present)\n",
			PS4GSProfile::enabled ? "enabled" : "disabled");
		s_host_poll_gate.Reset();
		ProbeLog("Host clock gate runtime: max_calls=%u cycle_interval=%u input_interval_ms=10\n",
			s_host_poll_gate.GetMaxCalls(), s_host_poll_gate.GetCycleInterval());
		s_host_poll_calls = s_last_host_poll_calls = 0;
		s_host_clock_checks = s_last_host_clock_checks = 0;
		s_last_log = 0.0;
		s_last_pause_log = 0.0;
		s_last_input = -1.0;
		s_last_ee_cycle = cpuRegs.cycle;
		s_previous_pad_buttons = s_previous_host_buttons = 0;
		s_blocked_pad_buttons = ~u32{0}; // Consume any launcher button still held.
		s_menu_chord_latched = s_game_menu_open = false;
		s_game_menu_selection = 0;
		s_continue_slot = s_use_vulkan_selector && platform == GamePlatform::PS2 ? PS4GameMenu::ContinueSlot() : 0;
		s_continue_ready_at = -1.0;
		s_continue_problem.clear();
		ProbeLog("Controller: OPTIONS=PS2 Start, touchpad=PS2 Select, L1+R1+L3+R3=emulator menu\n");
		if (s_continue_slot != 0)
			PS4GameMenu::ShowLoading(95, PS4GameMenu::ContinueText().c_str()); // stays until the state is loaded
		else if (s_use_vulkan_selector)
		{
			PS4GameMenu::ShowLoading(100, "Ready");
			Threading::Sleep(50);
			PS4GameMenu::HideLoading();
		}
		VMManager::SetPaused(false);
		PS4CPUSampler::Start(); // (AI-assisted) only with the marker vm-profile-cpu
		while (VMManager::GetState() != VMState::Stopping && VMManager::GetState() != VMState::Shutdown)
		{
			if (VMManager::GetState() == VMState::Paused)
			{
				// Keep reading menu controls while the EE is paused.
				s_in_paused_loop = true;
				if (s_continue_slot != 0)
					ContinueFromState();
				else
				{
					VMHostPoll();
					PS4GameMenu::RedrawInGame(); // (AI-assisted) themes: until everything has arrived
				}
				s_in_paused_loop = false;
				Threading::Sleep(PS4GameMenu::Themed() ? 8 : 16);
			}
			else
			{
				VMManager::Execute();
			}
		}
		PS4CPUSampler::Stop();
		PS4EEEventProfile::s_sampling.enabled = false;
		PS4EEHotspots::Reset(false);
		PS4EEHotspots::ResetBlockSampling(false);
		PS4EEEventProfile::s_sampling.gap_pending = false;
		PS4Remote::SetState(PS4Remote::State::Closing);
		ProbeLog("STAGE: VMManager::Shutdown\n");
		PS4Telemetry::Stage("vm-shutdown");
		VMManager::Shutdown(false);
	}
	else
	{
		if (s_use_vulkan_selector)
			PS4GameMenu::HideLoading();
		ProbeLog("VM initialization failed: %s\n", error.GetDescription().c_str());
		PS4Telemetry::Stage("vm-init-failed");
		// A failed mount is not an exit request. Reuse the clean-process return
		// path, since Initialize may already have shut down the shared GS device.
		s_return_to_main_menu.store(true, std::memory_order_release);
	}
	VMManager::Internal::CPUThreadShutdown();
	ProbeLog("VM lifecycle finished\n");
	return nullptr;
}

int main()
{
	mkdir("/data/PS4SX2", 0777);
	// (AI-assisted) Keep all runtime diagnostics together for FTP collection.
	mkdir("/data/PS4SX2/logs", 0777);
	const int migrated_logs = MigrateLegacyLogs();
	const auto archived_logs = PS4SessionLogs::ArchivePrevious();
	// If archiving fails, append rather than destroying the remaining evidence.
	const int log_flags = O_WRONLY | O_CREAT | (archived_logs.error ? O_APPEND : O_TRUNC);
	// (AI-assisted) Redirect descriptors without reopening or altering libc FILE
	// objects. The GS diagnostics use ProbeLog directly; needs proper testing.
	const char* stream_paths[] = {"/data/PS4SX2/logs/PCSX2-vm-stdout.log", "/data/PS4SX2/logs/PCSX2-vm-stderr.log"};
	for (int stream = 0; stream < 2; stream++)
	{
		const int fd = open(stream_paths[stream], log_flags, 0666);
		if (fd >= 0)
		{
			if (fd != stream + 1)
			{
				dup2(fd, stream + 1);
				close(fd);
			}
		}
	}
	// (AI-assisted) Before the first pthread_create: the logger, telemetry, Vulkan driver and
	// menu threads then stay off the EE/VU1/GS/audio cores. Workers pin themselves later.
	PS4ThreadAffinity::ConfineCurrentThreadToHelperCores("main");
	s_log = open("/data/PS4SX2/logs/PCSX2-vm-boot.log", log_flags, 0666);
	s_verbose_diag = access("/data/PS4SX2/vm-verbose-log", F_OK) == 0;
	const bool synchronous_log = access("/data/PS4SX2/vm-sync-log", F_OK) == 0 || s_verbose_diag;
	const bool kernel_log = access("/data/PS4SX2/vm-kernel-log", F_OK) == 0 || s_verbose_diag;
	const int log_thread_result = PS4ProbeLogger::Start(s_log, synchronous_log, kernel_log);
	// Live telemetry to PC debug server (reads /data/PS4SX2/telemetry.conf). Needs proper testing.
	const bool telemetry_started = PS4Telemetry::Start();
	// (AI-assisted) Remote test link; off without /data/PS4SX2/remote.conf.
	PS4Remote::Start();
	// Record entry before module loading, so a stalled re-launch still has a startup marker.
	ProbeLog("PS4SX2 Emu 1.00 CHD (AI-assisted) BUILD: PS4SX2-EMU-1.00-CHD-SMC-TELEMETRY\n");
	ProbeLog("Telemetry: start=%d\n", telemetry_started ? 1 : 0);
	// (AI-assisted) PGO: a record build starts counting to /data/PS4SX2/playtuned here.
	PS4PlayTuned::Start();
	PS4Telemetry::Stage("boot");
	ProbeLog("Telemetry: PC debug server target from /data/PS4SX2/telemetry.conf (create with 'host=PC_IP port=19423')\n");
	ProbeLog("Log directory: /data/PS4SX2/logs migrated=%d\n", migrated_logs);
	ProbeLog("Session archive: directory=%s moved=%d errno=%d\n",
		archived_logs.directory, archived_logs.moved, archived_logs.error);
	ProbeLog("PS4 log startup: fd=%d synchronous_marker=%d kernel_mirror=%d thread_result=%d verbose=%d\n", s_log, synchronous_log, kernel_log, log_thread_result, s_verbose_diag ? 1 : 0);
	PS4ProbeLogger::LogStatus();
	PS4Telemetry::Stage("loading-modules");
	ProbeLog("STAGE: loading system modules\n");
	const int system_service_result = sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SYSTEM_SERVICE);
	// (AI-assisted) Load VideoOut before the shared Vulkan menu/game device.
	const int video_out_result = sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_VIDEO_OUT);
	Log::SetHostOutputLevel(LOGLEVEL_DEV, ConsoleMessage);
	// (AI-assisted) v0.72 still queried the host clock 17–19k times/s in GoW FMV.
	// At the measured ~240M EE cycles/s, 131072 cycles span ~0.55 ms. The
	// call limit also allows progress without guest cycles; input latency on
	// much slower titles needs proper console testing. Paused VMs bypass this gate.
	// v0.86: 512/262144 halves that again and reduces per-event overhead in FMV.
	// v0.87: 1024/524288 halves Host_clock_checks again (FMV ~1.2k -> ~0.6k/s)
	// and benefits all games during busy loops. Needs proper testing on input latency and slow titles.
	// (AI-assisted) Fase 2: HostPollGate 1024/524288 -> 2048/1M. FMV loops hit VMHostPoll ~600k/s;
	// doubling the gate halves Host_clock_checks and CPU queue fences; input stays 100 Hz via 10ms throttle. Needs proper testing.
	const bool legacy_host_poll = access("/data/PS4SX2/vm-legacy-host-poll", F_OK) == 0;
	const u32 host_poll_calls = legacy_host_poll ? 64 : 2048;
	const u32 host_poll_cycles = legacy_host_poll ? 32768 : 1048576;
	s_host_poll_gate = HostPollGate(host_poll_calls, host_poll_cycles);
	ProbeLog("Host clock gate: max_calls=%u cycle_interval=%u input_interval_ms=10 legacy_marker=%d\n",
		host_poll_calls, host_poll_cycles, legacy_host_poll);
	ProbeLog("Launch profile: PAID=0x3800000000000011 APP_TYPE=1 ATTRIBUTE=0x10000 CATEGORY=gd\n");
	ProbeLog("Vulkan preflight: SystemService=%#x VideoOut=%#x\n", system_service_result, video_out_result);
	{
		MemorySettingsInterface folder_settings;
		ProbeLog("STAGE: emulator directories before launcher\n");
		PrepareEmulatorFolders(folder_settings);
	}
	// (AI-assisted) Never initialize RADV under the mini-app memory profile
	// observed in v0.49. This guard runs before CPUThreadInitialize or any GPU map.
	const size_t direct_memory = sceKernelGetDirectMemorySize();
	ProbeLog("Vulkan preflight: direct memory pool=%zu MiB\n", direct_memory / (1024 * 1024));
	if (direct_memory < 1024ULL * 1024 * 1024)
	{
		ProbeLog("Vulkan startup BLOCKED: application memory profile is too small; no GPU initialized\n");
		Log::SetHostOutputLevel(LOGLEVEL_NONE, nullptr);
		PS4ProbeLogger::Stop();
		if (s_log >= 0)
			fsync(s_log);
		sceSystemServiceLoadExec("exit", nullptr);
		return 1;
	}
	// Old one-shot files must not bypass the library after this package update.
	unlink("/data/PS4SX2/vm-launch-request");
	unlink("/data/PS4SX2/vm-launch-request.tmp");
	PS4ShaderCompiler::WarmUp();
	s_use_vulkan_selector = true;
	ProbeLog("STAGE: unified Vulkan library and VM; SDL/Piglet disabled\n");
	{
		// A new process must reopen both services and its own controller handle.
		sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_USER_SERVICE);
		sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_PAD);
		OrbisUserServiceUserId user = 0;
		int user_result = sceUserServiceGetInitialUser(&user);
		if (user_result != 0)
		{
			OrbisUserServiceInitializeParams params{};
			params.priority = ORBIS_KERNEL_PRIO_FIFO_LOWEST;
			const int init_result = sceUserServiceInitialize(&params);
			ProbeLog("Vulkan input: UserService init=%#x\n", init_result);
			user_result = sceUserServiceGetInitialUser(&user);
		}
		if (s_pad < 0)
		{
			const int pad_result = scePadInit();
			if (user_result == 0)
				s_pad = scePadOpen(user, 0, 0, nullptr);
			ProbeLog("Vulkan input: pad init=%#x user=%#x handle=%d\n", pad_result, user_result, s_pad);
		}
	}
	int rc = 0;
	s_return_to_main_menu.store(false, std::memory_order_release);
	pthread_attr_t attr;
	pthread_t cpu_thread;
	rc = pthread_attr_init(&attr);
	if (rc == 0)
	{
		rc = pthread_attr_setstacksize(&attr, 16 * 1024 * 1024);
		if (rc == 0)
			rc = pthread_create(&cpu_thread, &attr, RunVM, nullptr);
		pthread_attr_destroy(&attr);
		if (rc == 0)
			pthread_join(cpu_thread, nullptr);
	}
	if (rc != 0)
		ProbeLog("CPU thread failed: %d\n", rc);
	if (s_pad >= 0)
		scePadClose(s_pad);
	const bool relaunch_main_menu = rc == 0 && s_return_to_main_menu.load(std::memory_order_acquire);
	Log::SetHostOutputLevel(LOGLEVEL_NONE, nullptr);
	PS4Telemetry::Stage(relaunch_main_menu ? "exit-relaunch" : "exit");
	PS4PlayTuned::Stop();
	PS4Remote::Stop();
	PS4Telemetry::Stop();
	PS4ProbeLogger::Stop();
	if (s_log >= 0)
	{
		fsync(s_log);
		close(s_log);
	}
	if (relaunch_main_menu)
	{
		// VM teardown closes Vulkan/VideoOut resources. Reinitializing them in the
		// same process was the source of the return-to-menu crash; ask the shell to
		// start a clean selector process instead.
		sceSystemServiceLoadExec("/app0/eboot.bin", nullptr);
	}
	sceSystemServiceLoadExec("exit", nullptr);
	return rc == 0 ? 0 : 1;
}
