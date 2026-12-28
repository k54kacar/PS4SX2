// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "Common.h"
#include "Gif_Unit.h"
#include "MTVU.h"
#include "OrbisCopy.h" // vk-285-98
#include "OrbisEEDiag.h" // vk-285-100
#include "VMManager.h"
#include "Vif_Dynarec.h"
#include "OrbisEEProf.h"
#include "ps4/core/WorkerProfilePS4.h"

#include <thread>
#if defined(PCSX2_PS4_VM_BOOT)
#include "ps4/core/ThreadCPUMetricsPS4.h"
#include "ps4/core/CPUSamplerPS4.h"
#include "ps4/core/ThreadAffinityPS4.h"
#include "ps4/core/WaitSkipPS4.h"
#include "ps4/core/UnpackAheadPS4.h"
#include <unistd.h>
#endif

VU_Thread vu1Thread;
unsigned long long g_orbis_vu_idle_ticks, g_orbis_ee_waitvu_ticks, g_orbis_ee_vuring_ticks; // eerec-281
void OrbisCpuSample(int slot); // eerec-285 (GSRenderer.cpp)
void OrbisVUProfStart(); // vk-285-29 (orbis_eeprof.cpp)
std::atomic<int> g_orbis_vu_waiting{0}; // vk-285-29: the VU1 profiler skips the ring waits
// vk-285-74: VU1 cycles and program runs the MTVU thread executed (the [load] line prints them per
// second, so VU busy ms over VU1 cycles says how fast the recompiled code runs), and the vudump
// request the GS thread raises when /data/PCSX2/flags/vudump appears (served here, between
// programs, where the recompiler's lists can't change under it; x86/microVU.cpp).
std::atomic<u64> g_orbis_vu1_cycles{0}, g_orbis_vu1_runs{0};
std::atomic<int> g_orbis_vu1_dump_request{0};
void OrbisVU1Dump();
// vk-285-75: the emulated VU1 speed in percent, for Instant VU1 off (ExecuteVU): the busy time the EE
// sees is the recent programs' average cycles divided by this. Set by main-boot.cpp from the settings
// key EmuCore/Speedhacks/OrbisVU1Speed (gs.ini or a game's settings file; 25..800, default 100).
// Needs proper testing.
std::atomic<u32> g_orbis_vu1_speed{100};
// vk-285-77: how long VU1 programs run. Per second (GSRenderer.cpp prints "[vuruns]" and resets them):
// runs by length in VU1 cycles (<1k, <4k, <16k, <64k, <256k, <1M, <2.9M, and the rest, which is the
// 3M-cycle budget of one Execute: a program that didn't reach its E-bit), the longest run, and the start
// PC (bytes; 0xffff = continued, MSCNT) and VIF1 TOP of the last run of 1M cycles or more.
std::atomic<u32> g_orbis_vu1_run_hist[8];
std::atomic<u32> g_orbis_vu1_run_max{0}, g_orbis_vu1_long_pc{0}, g_orbis_vu1_long_top{0}, g_orbis_vu1_long_tpc{0};

// vk-285-80: the last 24 ring commands the MTVU thread ran (what reached VU1 memory before a program),
// and Shadow of the Colossus's lighting program (MSCAL 0xb0) checked at its start: it reads NLOOP at TOP
// (after copying qword 0 to 0x1a6) and counts down by 2, so an odd value can never end. Counts per second
// (GSRenderer.cpp prints them on the [vuruns] line) and the first 10 odd starts of a launch, each with the
// history. Needs proper testing.
std::atomic<u32> g_orbis_vu1_b0_runs{0}, g_orbis_vu1_b0_odd{0};

// vk-285-84: the EE thread's share of handing work to the VU thread (vk-285-83's SotC profile: about half
// of the EE thread at ~26,000 VU1 programs a frame). Set by main-boot.cpp from the settings keys
// EmuCore/Speedhacks/OrbisMTVUSpin and OrbisMTVUBatch (gs.ini or a game's settings file, live).
// - spin: the VU thread spins up to ~50 us for new work before it sleeps, so the EE's kick is rarely a
//   semaphore post (a system call; ~7% of the EE thread in that profile). Default on.
// - batch: inside a VIF1 transfer the kicks wait for its end (VU_Thread::BeginKickBatch). Default off.
// Needs proper testing.
std::atomic<int> g_orbis_mtvu_spin{1};
std::atomic<int> g_orbis_mtvu_batch{0};
// vk-285-90: the ring's length in KB (EmuCore/Speedhacks/OrbisMTVURingKB, live, taken at the next wrap):
// 16384 (the whole 16 MB buffer, as before) by default. A shorter lap keeps the lines the EE thread writes
// in the caches (a 16 MB lap comes back to lines long gone to memory). 256..16384. Needs proper testing.
std::atomic<u32> g_orbis_mtvu_ring_kb{16384};
extern std::atomic<u64> g_orbis_ee_evtests; // R5900.cpp
extern std::atomic<u64> g_orbis_ee_vif1ints; // Vif1_Dma.cpp
// Cumulative counts: event tests, VIF1 DMA interrupts, MTVU packets through the GIF fast path and through
// Execute, VIF1 unpacks handed to the VU thread, VU-thread kicks (locked adds on its semaphore), and
// (vk-285-93) ring wraps and the wraps that waited for the VU thread to leave the lap's first packet.
// vk-285-99: the VIF1 DMA tags read per ID (Vif1_Dma.cpp), for the [eestat] line.
extern u64 g_orbis_vif1_tag_ids[8];
void OrbisEETagStats(u64 out[8])
{
	for (int i = 0; i < 8; i++)
		out[i] = g_orbis_vif1_tag_ids[i];
}
void OrbisEEStats(u64 out[8])
{
	out[0] = g_orbis_ee_evtests.load(std::memory_order_relaxed);
	out[1] = g_orbis_ee_vif1ints.load(std::memory_order_relaxed);
	out[2] = gifUnit.orbis_mtvu_fast;
	out[3] = gifUnit.orbis_mtvu_slow;
	out[4] = vu1Thread.OrbisUnpacks(); // on the EE thread's line of VU_Thread
	out[5] = vu1Thread.OrbisKicks();
	out[6] = vu1Thread.OrbisWraps();
	out[7] = vu1Thread.OrbisLapWaits();
}
static s32 OrbisRingLimitWords(s32 buffer_words)
{
	u32 kb = g_orbis_mtvu_ring_kb.load(std::memory_order_relaxed);
	kb = std::clamp<u32>(kb, 256u, 16384u);
	return std::min<s32>(buffer_words, static_cast<s32>(kb * 256u)); // KB -> u32s
}
namespace
{
	struct OrbisMtvuHist
	{
		u8 type;
		u32 a, b, c, d;
	};
	OrbisMtvuHist s_orbis_hist[24];
	u32 s_orbis_hist_pos = 0;
	__fi void OrbisHist(u8 type, u32 a, u32 b, u32 c, u32 d)
	{
		s_orbis_hist[s_orbis_hist_pos % 24] = {type, a, b, c, d};
		s_orbis_hist_pos++;
	}
	// The history, oldest first, on the current line (the caller ends it).
	void OrbisPrintHist()
	{
		for (u32 i = 0; i < 24; i++)
		{
			const OrbisMtvuHist& h = s_orbis_hist[(s_orbis_hist_pos + i) % 24];
			switch (h.type)
			{
				case 1: printf(" [EXEC pc %04x top %03x at %u]", h.a, h.b, h.c); break;
				case 2: printf(" [UNPACK to %03x cmd %02x num %u size %u]", h.a, h.b, h.c, h.d); break;
				case 3: printf(" [DATA to %03x %u B]", h.a, h.b); break;
				case 4: printf(" [MICRO to %04x %u B]", h.a, h.b); break;
				case 5: printf(" [REGS]"); break;
				case 6: printf(" [WRAP at %u, lap %u]", h.a, h.b); break;
				default: break;
			}
		}
	}
} // namespace

#define MTVU_ALWAYS_KICK 0
#define MTVU_SYNC_MODE 0

// Rounds up a size in bytes for size in u32's
static __fi u32 size_u32(u32 x) { return (x + 3) >> 2; }

enum MTVU_EVENT
{
	MTVU_VU_EXECUTE,     // Execute VU program
	MTVU_VU_WRITE_MICRO, // Write to VU micro-mem
	MTVU_VU_WRITE_DATA,  // Write to VU data-mem
	MTVU_VU_WRITE_VIREGS,// Write to VU registers
	MTVU_VU_WRITE_VFREGS,// Write to VU registers
	MTVU_VIF_WRITE_COL,  // Write to Vif col reg
	MTVU_VIF_WRITE_ROW,  // Write to Vif row reg
	MTVU_VIF_UNPACK,     // Execute Vif Unpack
	MTVU_NULL_PACKET,    // Go back to beginning of buffer
	MTVU_RESET
};

// Calls the vif unpack functions from the MTVU thread
static void MTVU_Unpack(void* data, VIFregisters& vifRegs)
{
	PS4_WORKER_SCOPE(VUUnpack);
	u16 wl = vifRegs.cycle.wl > 0 ? vifRegs.cycle.wl : 256;
	bool isFill = vifRegs.cycle.cl < wl;
	if (newVifDynaRec)
		dVifUnpack<1>((u8*)data, isFill);
	else
		_nVifUnpack(1, (u8*)data, vifRegs.mode, isFill);
}

// Called on Saving/Loading states...
bool SaveStateBase::mtvuFreeze()
{
	if (!FreezeTag("MTVU"))
		return false;

	pxAssert(vu1Thread.IsDone());
	if (!IsSaving())
	{
		vu1Thread.Reset();
		vu1Thread.WriteCol(vif1);
		vu1Thread.WriteRow(vif1);
		vu1Thread.WriteMicroMem(0, VU1.Micro, 0x4000);
		vu1Thread.WriteDataMem(0, VU1.Mem, 0x4000);
		vu1Thread.WriteVIRegs(&VU1.VI[0]);
		vu1Thread.WriteVFRegs(&VU1.VF[0]);
	}
	for (size_t i = 0; i < 4; ++i)
	{
		unsigned int v = vu1Thread.vuCycles[i].load();
		Freeze(v);
	}

	u32 gsInterrupts = vu1Thread.mtvuInterrupts.load();
	Freeze(gsInterrupts);
	vu1Thread.mtvuInterrupts.store(gsInterrupts);
	u64 gsSignal = vu1Thread.gsSignal.load();
	Freeze(gsSignal);
	vu1Thread.gsSignal.store(gsSignal);
	u64 gsLabel = vu1Thread.gsLabel.load();
	Freeze(gsLabel);
	vu1Thread.gsLabel.store(gsLabel);

	Freeze(vu1Thread.vuCycleIdx);
	return IsOkay();
}

VU_Thread::VU_Thread()
{
	Reset();
}

VU_Thread::~VU_Thread()
{
	Close();
}

void VU_Thread::Open()
{
	if (IsOpen())
		return;

	Reset();
	semaEvent.Reset();
	m_shutdown_flag.store(false, std::memory_order_release);
	m_thread.SetStackSize(VMManager::EMU_THREAD_STACK_SIZE);
	m_thread.Start([this]() { ExecuteRingBuffer(); });
#if defined(PCSX2_PS4_VM_BOOT)
	if (PS4UnpackAhead::s_on)
	{
		m_ps4_unpack_stop.store(false, std::memory_order_release);
		m_ps4_unpack_thread.SetStackSize(256 * 1024);
		// Without this thread the VU1 thread unpacks everything itself.
		if (!m_ps4_unpack_thread.Start([this]() { PS4UnpackThread(); }))
			Console.Error("The thread that unpacks for VU1 did not start");
	}
#endif
}

void VU_Thread::Close()
{
	if (!IsOpen())
		return;

#if defined(PCSX2_PS4_VM_BOOT)
	if (m_ps4_unpack_thread.Joinable())
	{
		m_ps4_unpack_stop.store(true, std::memory_order_release);
		m_ps4_unpack_thread.Join();
	}
#endif
	m_shutdown_flag.store(true, std::memory_order_release);
	semaEvent.NotifyOfWork();
	m_thread.Join();
}

void VU_Thread::Reset()
{
#if defined(PCSX2_PS4_VM_BOOT)
	// (AI-assisted) The helper thread looks at the ring only with the lock.
	PS4UnpackAhead::Lock();
	PS4UnpackAhead::s_shared.pos.store(0, std::memory_order_relaxed);
	PS4UnpackAhead::s_shared.closed.store(0, std::memory_order_relaxed);
	PS4UnpackAhead::s_shared.taken.store(0, std::memory_order_relaxed);
	PS4UnpackAhead::s_shared.open = false;
#endif
	vuCycleIdx = 0;
	m_ato_write_pos = 0;
	m_write_pos = 0;
	m_ato_read_pos = 0;
	m_read_pos = 0;
	m_cached_read_pos = 0; // vk-285-84
	m_defer_kicks = false;
	m_kick_pending = false;
#if defined(PCSX2_PS4_VM_BOOT)
	m_ps4_kick_pos = 0;
#endif
	m_orbis_batch = g_orbis_mtvu_batch.load(std::memory_order_relaxed) != 0; // vk-285-90
	m_orbis_ring_limit = OrbisRingLimitWords(buffer_size);
	std::memset(&vif, 0, sizeof(vif));
	std::memset(&vifRegs, 0, sizeof(vifRegs));
	for (size_t i = 0; i < 4; ++i)
		vu1Thread.vuCycles[i] = 0;
	vu1Thread.mtvuInterrupts = 0;
#if defined(PCSX2_PS4_VM_BOOT)
	PS4UnpackAhead::Unlock();
#endif
}

#if defined(PCSX2_PS4_VM_BOOT)
// (AI-assisted) The unpacks ahead of the VU1 programs: see ps4/core/UnpackAheadPS4.h. Needs proper testing.
extern void dVifUnpackPicture(u8* to, u32 cmd, u32 usn, u32 start_aligned, const VIFregisters& regs, const u8* data); // Vif_Dynarec.cpp

// What belongs to a batch: the unpacks, and the row and column of their mask.
static __fi bool PS4IsUnpack(u32 tag) { return tag >= MTVU_VIF_WRITE_COL && tag <= MTVU_VIF_UNPACK; }
static_assert(MTVU_VIF_WRITE_ROW == MTVU_VIF_WRITE_COL + 1 && MTVU_VIF_UNPACK == MTVU_VIF_WRITE_ROW + 1);

// Where an unpack (VifUnpack) has its parts, in words.
static constexpr u32 PS4_UNPACK_REGS = 1 + (offsetof(vifStruct, StructEnd) - offsetof(vifStruct, tag) + 3) / 4;
static constexpr u32 PS4_UNPACK_SIZE = PS4_UNPACK_REGS + sizeof(VIFregistersMTVU) / 4;

// The place in the ring after the record at `pos`; `pos` itself for a command that does not exist (OrbisBadCommand). The
// sizes are those that the functions below write and ExecuteRingBuffer reads.
static __fi s32 PS4NextRecord(const u32* ring, s32 pos)
{
	const u32* const r = &ring[pos];
	switch (r[0])
	{
		case MTVU_VU_EXECUTE: return pos + 5;
		case MTVU_VU_WRITE_MICRO:
		case MTVU_VU_WRITE_DATA: return pos + 3 + size_u32(r[2]);
		case MTVU_VU_WRITE_VIREGS: return pos + 1 + size_u32(size_u32(32));
		case MTVU_VU_WRITE_VFREGS: return pos + 1 + size_u32(size_u32(4 * 32));
		case MTVU_VIF_WRITE_COL:
		case MTVU_VIF_WRITE_ROW: return pos + 1 + size_u32(sizeof(vifStruct::MaskRow));
		case MTVU_VIF_UNPACK: return pos + PS4_UNPACK_SIZE + 1 + size_u32(r[PS4_UNPACK_SIZE]);
		case MTVU_NULL_PACKET: return 0;
		default: return pos;
	}
}

// The helper thread, with the lock: goes on from s_shared.pos until there is no more, all batches are in use, the VU1 thread
// wants the lock, or an unpack comes that is left to the VU1 thread. Returns whether it got any further.
bool VU_Thread::PS4UnpackAheadSteps()
{
	using namespace PS4UnpackAhead;
	static VIFregisters regs; // only what dVifUnpackPicture reads
	static s32 left_at = -1;
	Shared& s = s_shared;
	s32 pos = s.pos.load(std::memory_order_relaxed), end = pos;
	u64 unpacks = 0;
	bool any = false;
	while (s.wanted.load(std::memory_order_relaxed) == 0)
	{
		if (pos == end) // the EE thread writes there all the time: not a look for each record
		{
			end = GetWritePos();
			if (pos == end)
				break;
		}
		const u32* const r = &buffer[pos];
		const s32 next = PS4NextRecord(buffer, pos);
		if (PS4IsUnpack(r[0]))
		{
			const u32 closed = s.closed.load(std::memory_order_relaxed);
			Batch& b = s_batch[closed % MAX_BATCHES];
			if (!s.open)
			{
				if (closed - s.taken.load(std::memory_order_acquire) >= s_batches)
					break;
				OpenBatch(b, pos);
				s.open = true;
			}
			if (r[0] == MTVU_VIF_UNPACK)
			{
				const VIFregistersMTVU& in = *reinterpret_cast<const VIFregistersMTVU*>(r + PS4_UNPACK_REGS);
				const u32 first = (r[1] & 0x3ff0) / 16, cmd = r[5], cl = in.cycle.cl, wl = in.cycle.wl;
				if (in.num - 1 >= 256 || !Simple(cmd, nVifT[cmd & 0xf], in.mask, first, in.num, cl, wl))
				{
					if (b.end != b.start)
						CloseBatch();
					s.open = false;
					if (left_at != pos)
						Add(s_count.left, 1);
					left_at = pos;
					break;
				}
				regs.cycle = in.cycle;
				regs.mode = in.mode;
				regs.num = in.num;
				regs.mask = in.mask;
				dVifUnpackPicture(s_picture[closed % MAX_BATCHES].mem + first * 16, cmd, r[8] & 0xff, (r[8] >> 8) & 0xff, regs,
					reinterpret_cast<const u8*>(r + PS4_UNPACK_SIZE + 1));
				Mark(b.written, first, in.num, cl, wl);
				unpacks++;
			}
			else
				std::memcpy(r[0] == MTVU_VIF_WRITE_ROW ? &vif.MaskRow : &vif.MaskCol, r + 1, sizeof(vif.MaskRow));
			b.end = next;
		}
		else
		{
			if (s.open)
				CloseBatch();
			if (next == pos)
				break;
		}
		pos = next;
		s.pos.store(pos, std::memory_order_release);
		any = true;
	}
	Add(s_count.ahead, unpacks);
	return any;
}

void VU_Thread::PS4UnpackThread()
{
	Threading::SetNameOfCurrentThread("VU1 unpacks");
	PS4ThreadAffinity::ConfineCurrentThreadNearVU1("VU1 unpacks");
	u32 nothing = 0; // times in a row
	while (!m_ps4_unpack_stop.load(std::memory_order_acquire))
	{
		if (!PS4UnpackAhead::TryLock()) // the VU1 thread is unpacking
		{
			_mm_pause();
			continue;
		}
		const bool any = newVifDynaRec && PS4UnpackAheadSteps();
		PS4UnpackAhead::Unlock();
		if (any)
		{
			nothing = 0;
			continue;
		}
		// The batches are full or the ring is empty. No thread wakes this one, that would cost them time: with a short sleep
		// there are still batches left when it goes on, and if there is little in the ring the VU1 thread is not late.
		PS4ThreadCPUMetrics::Sample(PS4ThreadCPUMetrics::Role::Unpacks);
		PS4UnpackAhead::Add(PS4UnpackAhead::s_count.sleeps, 1);
		usleep(nothing < 100 ? PS4UnpackAhead::s_sleep_us : 1000);
		nothing++;
	}
}

// The VU1 thread, at an unpack: does all unpacks from here to the next other command, or as many as there are already.
void VU_Thread::PS4TakeUnpacks()
{
	using namespace PS4UnpackAhead;
	Shared& s = s_shared;
	const u32 taken = s.taken.load(std::memory_order_relaxed);
	if (s.closed.load(std::memory_order_acquire) == taken)
	{
		Lock();
		if (s.closed.load(std::memory_order_relaxed) == taken)
		{
			if (s.open)
				CloseBatch(); // as far as it has got
			else
			{
				// Not ahead, so s.pos is here too. As ExecuteRingBuffer does it without the helper thread.
				u64 unpacks = 0;
				do
				{
					const u32 tag = Read();
					if (tag == MTVU_VIF_UNPACK)
					{
						Read(&vif.tag, static_cast<u32>((uptr)&vif.StructEnd - (uptr)&vif.tag));
						ReadRegs(&vifRegs);
						const u32 size = Read();
						OrbisHist(2, (vif.tag.addr >> 4) & 0x3ff, vif.tag.cmd & 0xff, vifRegs.num, size);
						MTVU_Unpack(&buffer[m_read_pos], vifRegs);
						m_read_pos += size_u32(size);
						unpacks++;
					}
					else if (tag == MTVU_VIF_WRITE_ROW)
						Read(&vif.MaskRow, sizeof(vif.MaskRow));
					else
						Read(&vif.MaskCol, sizeof(vif.MaskCol));
				} while (m_read_pos != GetWritePos() && PS4IsUnpack(buffer[m_read_pos]));
				s.pos.store(m_read_pos, std::memory_order_release);
				Unlock();
				Add(s_count.self, unpacks);
				return;
			}
		}
		Unlock();
	}
	PS4_WORKER_SCOPE(VUUnpack);
	const Batch& b = s_batch[taken % MAX_BATCHES];
	const u32 quads = CopyBatch(b, s_picture[taken % MAX_BATCHES].mem, VU1.Mem);
	OrbisHist(2, b.runs != 0 ? b.run[0].first : 0, 0, quads, static_cast<u32>(b.end - b.start) * 4);
	Add(s_count.batches, 1);
	Add(s_count.quads, quads);
	Add(s_count.runs, b.runs);
	m_read_pos = b.end;
	s.taken.store(taken + 1, std::memory_order_release);
}

// The VU1 thread, before any other command: the helper thread may not look at it any more once it is done, because then the
// EE thread can use its place in the ring again. Nearly always the helper thread is already past it.
__fi void VU_Thread::PS4PassCommand()
{
	std::atomic<s32>& pos = PS4UnpackAhead::s_shared.pos;
	if (pos.load(std::memory_order_acquire) != m_read_pos) [[likely]]
		return;
	PS4UnpackAhead::Lock();
	if (pos.load(std::memory_order_relaxed) == m_read_pos)
		pos.store(PS4NextRecord(buffer, m_read_pos), std::memory_order_release);
	PS4UnpackAhead::Unlock();
}
#endif

void VU_Thread::ExecuteRingBuffer()
{
#if defined(PCSX2_PS4_VM_BOOT)
	u32 cpu_sample_commands = 0;
#endif
	Threading::SetNameOfCurrentThread("MTVU");
#if defined(PCSX2_PS4_VM_BOOT)
	PS4ThreadAffinity::PinCurrentThread("VU1", 3);
	PS4CPUSampler::ThreadStarted(PS4CPUSampler::VU1Thread);
#endif

	for (;;)
	{
		{
			PS4_WORKER_SCOPE(VUIdle);
			const unsigned long long t0 = __builtin_ia32_rdtsc(); // eerec-281
			g_orbis_vu_waiting.store(1, std::memory_order_relaxed); // vk-285-29
#if defined(PCSX2_PS4_VM_BOOT)
			PS4ThreadCPUMetrics::Sample(PS4ThreadCPUMetrics::Role::VU1);
#endif
			if (g_orbis_mtvu_spin.load(std::memory_order_relaxed)) // vk-285-84
				semaEvent.WaitForWorkWithSpin();
			else
				semaEvent.WaitForWork();
			g_orbis_vu_waiting.store(0, std::memory_order_relaxed);
			g_orbis_vu_idle_ticks += __builtin_ia32_rdtsc() - t0;
			OrbisCpuSample(2); // eerec-285
			OrbisVUProfStart(); // vk-285-29
		}
		if (m_shutdown_flag.load(std::memory_order_acquire))
			break;

		while (m_ato_read_pos.load(std::memory_order_relaxed) != GetWritePos())
		{
#if defined(PCSX2_PS4_VM_BOOT)
			if (PS4UnpackAhead::s_on)
			{
				if (PS4IsUnpack(buffer[m_read_pos]))
				{
					PS4TakeUnpacks();
					CommitReadPos();
					continue;
				}
				PS4PassCommand();
			}
#endif
			u32 tag = Read();
#if defined(PCSX2_PS4_VM_BOOT)
			// (AI-assisted) Avoid a clock check for every VU command in a busy ring.
			if ((++cpu_sample_commands & 255) == 0)
				PS4ThreadCPUMetrics::Sample(PS4ThreadCPUMetrics::Role::VU1);
#endif
			switch (tag)
			{
				case MTVU_VU_EXECUTE:
				{
					VU1.cycle = 0;
					s32 addr = Read();
					vifRegs.top = Read();
					vifRegs.itop = Read();
					vuFBRST = Read();
					if (addr != -1)
						VU1.VI[REG_TPC].UL = addr & 0x7FF;
					// vk-285-80: the lighting program's count, checked before it runs.
					if (addr != -1 && (addr & 0x7ff) == (0xb0 >> 3))
					{
						const u32* mem = reinterpret_cast<const u32*>(VU1.Mem);
						const u32 top = vifRegs.top & 0x3ff;
						// vk-285-81: the program reads its count with ILWR.x vi03, 0(vi00): qword 0, whatever TOP is
						// (vk-285-80 misread it as TOP). A count of 0 makes the loop go round 32768 times (~1M cycles),
						// its stores sweeping all of VU1 memory.
						const u32 nloop = mem[0] & 0x7fff;
						g_orbis_vu1_b0_runs.store(g_orbis_vu1_b0_runs.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
						if ((nloop & 1) || nloop == 0)
						{
							g_orbis_vu1_b0_odd.store(g_orbis_vu1_b0_odd.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
							static u32 s_logged = 0;
							if (s_logged < 10)
							{
								s_logged++;
								printf("[vuodd] #%u MSCAL 00b0 top %03x itop %03x nloop %u (odd or 0) | q[0] %08x %08x %08x %08x | q[top] %08x %08x %08x %08x | "
									   "q[1a6] %08x %08x %08x %08x | last ring commands (oldest first):",
									s_logged, top, vifRegs.itop & 0x3ff, nloop, mem[0], mem[1], mem[2], mem[3], mem[top * 4], mem[top * 4 + 1],
									mem[top * 4 + 2], mem[top * 4 + 3], mem[0x1a6 * 4], mem[0x1a6 * 4 + 1], mem[0x1a6 * 4 + 2], mem[0x1a6 * 4 + 3]);
								OrbisPrintHist();
								printf("\n");
								fflush(stdout);
							}
						}
					}
					OrbisHist(1, addr == -1 ? 0xffffu : static_cast<u32>(addr & 0x7ff) * 8, vifRegs.top & 0x3ff, static_cast<u32>(m_read_pos - 5), 0);
					// vk-285-82: the state each run starts from, for the long-run log after it.
					const u32 orbis_start_tpc = (VU1.VI[REG_TPC].UL & 0x7ff) * 8;
					const u16 orbis_start_vi3 = VU1.VI[3].US[0], orbis_start_vi4 = VU1.VI[4].US[0];
					const u32 orbis_start_q0 = reinterpret_cast<const u32*>(VU1.Mem)[0];
					CpuVU1->SetStartPC(VU1.VI[REG_TPC].UL << 3);
					{
						PS4_WORKER_SCOPE(VUExecute);
						CpuVU1->Execute(vu1RunCycles);
					}
					gifUnit.gifPath[GIF_PATH_1].FinishGSPacketMTVU();
					semaXGkick.Post(); // Tell MTGS a path1 packet is complete
					vuCycles[vuCycleIdx].store(VU1.cycle, std::memory_order_release);
					vuCycleIdx = (vuCycleIdx + 1) & 3;
					// vk-285-74: only this thread writes them, so no locked adds.
					g_orbis_vu1_cycles.store(g_orbis_vu1_cycles.load(std::memory_order_relaxed) + VU1.cycle, std::memory_order_relaxed);
					g_orbis_vu1_runs.store(g_orbis_vu1_runs.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
					{
						// vk-285-77: the run's length (the GS thread reads and resets these once a second).
						const u64 c = VU1.cycle;
						const int b = c < 1024 ? 0 : c < 4096 ? 1 : c < 16384 ? 2 : c < 65536 ? 3 : c < 262144 ? 4 :
							c < 1048576 ? 5 : c < 2900000 ? 6 : 7;
						g_orbis_vu1_run_hist[b].store(g_orbis_vu1_run_hist[b].load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
						const u32 c32 = static_cast<u32>(std::min<u64>(c, 0xffffffffu));
						if (c32 > g_orbis_vu1_run_max.load(std::memory_order_relaxed))
							g_orbis_vu1_run_max.store(c32, std::memory_order_relaxed);
						if (b >= 6)
						{
							// vk-285-82: every run of 1M cycles or more, the first 40 of a launch: where and with what it
							// started (a continuation starts at its TPC with the VI registers the last run left).
							static u32 s_long_logged = 0;
							if (s_long_logged < 40)
							{
								s_long_logged++;
								printf("[vulong] #%u %s %04x -> stop %04x, %llu cycles | at start: vi03 %04x vi04 %04x q0.x %08x top %03x | at stop: vi03 %04x vi04 %04x\n",
									s_long_logged, addr == -1 ? "MSCNT from" : "MSCAL", orbis_start_tpc, VU1.VI[REG_TPC].UL * 8,
									static_cast<unsigned long long>(c), orbis_start_vi3, orbis_start_vi4, orbis_start_q0, vifRegs.top & 0x3ff,
									VU1.VI[3].US[0], VU1.VI[4].US[0]);
								fflush(stdout);
							}
							g_orbis_vu1_long_pc.store(addr == -1 ? 0xffffu : static_cast<u32>(addr & 0x7ff) * 8, std::memory_order_relaxed);
							g_orbis_vu1_long_top.store(vifRegs.top, std::memory_order_relaxed);
							g_orbis_vu1_long_tpc.store(VU1.VI[REG_TPC].UL * 8, std::memory_order_relaxed);
						}
						if (b == 7)
						{
							// vk-285-78: a run that used the whole budget: its VI registers and the qwords the
							// program reads its count from (0, TOP, 0x1a6: Shadow of the Colossus's lighting program
							// copies qword 0 to 0x1a6 and reads NLOOP at TOP), the first 12 of a launch, then one
							// every ~5 s. Needs proper testing.
							static u32 s_logged = 0;
							static u64 s_last = 0;
							const u64 now = __builtin_ia32_rdtsc();
							if (s_logged < 12 || now - s_last > 5ull * 1600000000ull)
							{
								s_logged++;
								s_last = now;
								const u32* mem = reinterpret_cast<const u32*>(VU1.Mem);
								const auto q = [mem](u32 qw, char* out, size_t n) {
									const u32 i = (qw & 0x3ff) * 4;
									snprintf(out, n, "%08x %08x %08x %08x", mem[i], mem[i + 1], mem[i + 2], mem[i + 3]);
								};
								char q0[40], qt[40], qb[40];
								q(0, q0, sizeof(q0));
								q(vifRegs.top, qt, sizeof(qt));
								q(0x1a6, qb, sizeof(qb));
								printf("[vurunaway] start %04x stop %04x top %03x itop %03x | vi1-15:", addr == -1 ? 0xffffu :
									static_cast<u32>(addr & 0x7ff) * 8, VU1.VI[REG_TPC].UL * 8, vifRegs.top, vifRegs.itop);
								for (int i = 1; i < 16; i++)
									printf(" %04x", VU1.VI[i].US[0]);
								printf(" | q[0] %s | q[top] %s | q[1a6] %s\n", q0, qt, qb);
								fflush(stdout);
							}
						}
					}
					if (g_orbis_vu1_dump_request.load(std::memory_order_relaxed)) [[unlikely]]
					{
						g_orbis_vu1_dump_request.store(0, std::memory_order_relaxed);
						OrbisVU1Dump();
					}
					break;
				}
				case MTVU_VU_WRITE_MICRO:
				{
					u32 vu_micro_addr = Read();
					u32 size = Read();
					OrbisHist(4, vu_micro_addr, size, 0, 0); // vk-285-80
					CpuVU1->Clear(vu_micro_addr, size);
					Read(&VU1.Micro[vu_micro_addr], size);
					break;
				}
				case MTVU_VU_WRITE_DATA:
				{
					u32 vu_data_addr = Read();
					u32 size = Read();
					OrbisHist(3, vu_data_addr >> 4, size, 0, 0); // vk-285-80
					Read(&VU1.Mem[vu_data_addr], size);
					break;
				}
				case MTVU_VU_WRITE_VIREGS:
					OrbisHist(5, 0, 0, 0, 0); // vk-285-80
					Read(&VU1.VI, size_u32(32));
					break;
				case MTVU_VU_WRITE_VFREGS:
					OrbisHist(5, 1, 0, 0, 0); // vk-285-80
					Read(&VU1.VF, size_u32(4*32));
					break;
				case MTVU_VIF_WRITE_COL:
					Read(&vif.MaskCol, sizeof(vif.MaskCol));
					break;
				case MTVU_VIF_WRITE_ROW:
					Read(&vif.MaskRow, sizeof(vif.MaskRow));
					break;
				case MTVU_VIF_UNPACK:
				{
					u32 vif_copy_size = static_cast<u32>((uptr)&vif.StructEnd - (uptr)&vif.tag);
					Read(&vif.tag, vif_copy_size);
					ReadRegs(&vifRegs);
					u32 size = Read();
					OrbisHist(2, (vif.tag.addr >> 4) & 0x3ff, vif.tag.cmd & 0xff, vifRegs.num, size); // vk-285-80
					MTVU_Unpack(&buffer[m_read_pos], vifRegs);
					m_read_pos += size_u32(size);
					break;
				}
				case MTVU_NULL_PACKET:
					m_orbis_rlaps++; // vk-285-93
					OrbisHist(6, static_cast<u32>(m_read_pos - 1), m_orbis_rlaps, 0, 0);
					m_read_pos = 0;
					break;
				default:
					// vk-285-93: was jNO_DEFAULT (a bad command jumped through the switch's table into the
					// weeds; vk-285-92's crashes at 6x). Now a report, then a stop.
					OrbisBadCommand(tag);
			}

			CommitReadPos();
		}
	}

	semaEvent.Kill();
}


// Should only be called by ReserveSpace()
__ri void VU_Thread::WaitOnSize(s32 size)
{
	// PS5 port (vk-285-9): every ReserveSpace comes through here, so test for room first; the [load]
	// timer (two rdtsc) and the profiler's wait scope (two locked ops) cost ~2% of the EE thread at a
	// fight's peak when they ran for every packet (vk-285-8 profile). Same conditions as the loop.
	// vk-285-84: first against the last read position this thread loaded (see m_cached_read_pos in
	// MTVU.h: an old value only under-states the room), then the shared one.
	{
		const s32 readPos = m_cached_read_pos;
		if (readPos <= m_write_pos || readPos > m_write_pos + size + _4kb)
			return;
	}
	{
		const s32 readPos = GetReadPos();
		m_cached_read_pos = readPos;
		if (readPos <= m_write_pos || readPos > m_write_pos + size + _4kb)
			return;
	}
	struct OrbisRingTimer { unsigned long long t0 = __builtin_ia32_rdtsc(); ~OrbisRingTimer() { g_orbis_ee_vuring_ticks += __builtin_ia32_rdtsc() - t0; } } orbis_ring_timer; // eerec-281
	OrbisEEWaitScope orbis_wait(PS4EEWait::Ring); // vk-285-8
	for (;;)
	{
		s32 readPos = GetReadPos();
		m_cached_read_pos = readPos; // vk-285-84
		if (readPos <= m_write_pos)
			break; // MTVU is reading in back of write_pos
		// FIXME greg: there is a bug somewhere in the queue pointer
		// management. It creates a deadlock/corruption in SotC intro (before
		// the first menu). I added a 4KB safety net which seem to avoid to
		// trigger the bug.
		// Note: a wait lock instead of a yield also helps to avoid the bug.
		if (readPos > m_write_pos + size + _4kb)
			break; // Enough free front space
		{          // Let MTVU run to free up buffer space
			KickStart();
			// Locking might trigger a full flush of the ring buffer. Yield
			// will be more aggressive, and only flush the minimal size.
			// Performance will be smoother but it will consume extra CPU cycle
			// on the EE thread (not an issue on 4 cores).
			std::this_thread::yield();
		}
	}
}

// PS5 port (vk-285-93): the wrap's missing wait. Ring positions don't say which lap they're in, and the
// checks above take a read position at or behind the write position as "the VU thread is behind, in this
// lap". That's wrong for one value: a read position of 0 when the write position goes back to 0. The VU
// thread then stands at the start of the lap just written (on its first packet, whose end it hasn't stored
// yet), with the whole lap unread, and both sides see an empty ring: WaitOnSize finds room at 0 and the new
// lap's first packets go over the old lap's; the VU thread, done with its packet, reads on at the new lap's
// data. It happens when the ring runs full (the EE a lap ahead, waiting in WaitOnSize), which is SotC's
// heavy view at 6x (vuring 100..300 ms a second): when the VU thread wraps, the EE is only the 4K-word
// safety margin from its own wrap, and a VU1 program at the lap's start (it may wait for the GS thread in its
// XGKICK) can outlast the EE's writing of those 16 KB. Both of vk-285-92's crashes read their bad command at position 5,
// right after a 5-word MTVU_VU_EXECUTE at 0. (Upstream's "FIXME greg" above is likely this bug; its 4 KB
// net only narrows the window.)
// So before the write position goes back to 0, wait for the read position to be past this lap's first
// packet and not past the NULL packet at null_pos (still in this lap: a lap cut shorter by OrbisMTVURingKB
// can leave the VU thread in the one before, beyond null_pos). The VU thread can't be at 0 again until it
// follows that NULL packet, which it can't see before the new write position is stored.
void VU_Thread::OrbisWaitLapStart(s32 null_pos)
{
	s32 readPos = GetReadPos();
	if (readPos != 0 && readPos <= null_pos) [[likely]]
		return;
	m_orbis_lap_waits++;
	struct OrbisRingTimer { unsigned long long t0 = __builtin_ia32_rdtsc(); ~OrbisRingTimer() { g_orbis_ee_vuring_ticks += __builtin_ia32_rdtsc() - t0; } } orbis_ring_timer;
	OrbisEEWaitScope orbis_wait(PS4EEWait::Ring);
	do
	{
		KickStart();
		std::this_thread::yield();
		readPos = GetReadPos();
	} while (readPos == 0 || readPos > null_pos);
	m_cached_read_pos = readPos;
}

// PS5 port (vk-285-93): a ring command the VU thread doesn't know. A report on boot.log (the command, where,
// both positions, the laps each side went round, the ring's words around it, and the last 24 commands run),
// then a stop: carrying on would leave the GS thread waiting for XGKICKs of programs never run.
void VU_Thread::OrbisBadCommand(u32 tag)
{
	const s32 pos = m_read_pos - 1;
	printf("[mtvubad] unknown ring command %08x at %d | read pos %d (stored %d), write pos stored %d (EE's own %d), limit %d words | "
		   "VU thread laps %u, EE wraps %llu, EE lap-start waits %llu\n",
		tag, pos, m_read_pos, m_ato_read_pos.load(std::memory_order_relaxed), m_ato_write_pos.load(std::memory_order_relaxed),
		m_write_pos, m_orbis_ring_limit, m_orbis_rlaps, static_cast<unsigned long long>(m_orbis_wraps),
		static_cast<unsigned long long>(m_orbis_lap_waits));
	const s32 from = std::max<s32>(0, pos - 24), to = std::min<s32>(buffer_size, pos + 40);
	printf("[mtvubad] ring words %d..%d:", from, to - 1);
	for (s32 i = from; i < to; i++)
		printf(i == pos ? " <%08x>" : " %08x", buffer[i]);
	printf("\n[mtvubad] last ring commands run (oldest first):");
	OrbisPrintHist();
	printf("\n");
	fflush(stdout);
	__builtin_trap();
}

// Makes sure theres enough room in the ring buffer
// to write a continuous 'size * sizeof(u32)' bytes
void VU_Thread::ReserveSpace(s32 size)
{
	pxAssert(m_write_pos < buffer_size);
	pxAssert(size < buffer_size);
	pxAssert(size > 0);

	if (m_write_pos + size > (m_orbis_ring_limit - 1)) // vk-285-90: was buffer_size
	{
		WaitOnSize(1); // Size of MTVU_NULL_PACKET
		Write(MTVU_NULL_PACKET);
		// vk-285-93: not before the VU thread has left this lap's first packet (see OrbisWaitLapStart).
		OrbisWaitLapStart(m_write_pos - 1);
		// Reset local write pointer/position
		m_write_pos = 0;
		CommitWritePos();
		m_orbis_wraps++;
		// vk-285-84: a fresh read position for the new lap (the cached one is only ever older).
		m_cached_read_pos = GetReadPos();
		// vk-285-90: the next lap's length. The VU thread may still be reading the last lap past a new,
		// shorter limit: it wraps at the NULL packet above, and WaitOnSize sees it as ahead (room enough).
		m_orbis_ring_limit = OrbisRingLimitWords(buffer_size);
	}

	WaitOnSize(size);

	// PS5 port (vk-285-99): the ring's lines 1 KB past this packet's end, asked for with write intent. Each
	// was last touched a 16 MB lap ago and is long out of the caches, so the packets' stores (~0.9 GB/s of
	// them in Shadow of the Colossus's heavy view) each waited on a read from memory in the store queue, and
	// every load that had to wait for an older store (see VifUnpack) waited on those. Needs proper testing.
	if (g_orbis_pfw.load(std::memory_order_relaxed)) // vk-285-100: flags/nopfw turns these off, live
	{
		constexpr s32 ahead = 256; // u32s: the lines this packet's span will be 1 KB on
		const s32 to = std::min<s32>(m_write_pos + size + ahead, m_orbis_ring_limit);
		for (s32 at = (m_write_pos + ahead) & ~15; at < to; at += 16)
			__builtin_prefetch(&buffer[at], 1, 3);
	}
}

// Use this when reading read_pos from ee thread
__fi s32 VU_Thread::GetReadPos()
{
	return m_ato_read_pos.load(std::memory_order_acquire);
}

// Use this when reading write_pos from vu thread
__fi s32 VU_Thread::GetWritePos()
{
	return m_ato_write_pos.load(std::memory_order_acquire);
}

// Gets the effective write pointer after
__fi u32* VU_Thread::GetWritePtr()
{
	pxAssert(m_write_pos < buffer_size);
	return &buffer[m_write_pos];
}

__fi void VU_Thread::CommitWritePos()
{
	m_ato_write_pos.store(m_write_pos, std::memory_order_release);

	if (MTVU_ALWAYS_KICK)
		KickStart();
	if (MTVU_SYNC_MODE)
		WaitVU();
}

__fi void VU_Thread::CommitReadPos()
{
	m_ato_read_pos.store(m_read_pos, std::memory_order_release);
}

__fi u32 VU_Thread::Read()
{
	u32 ret = buffer[m_read_pos];
	m_read_pos++;
	return ret;
}

__fi void VU_Thread::Read(void* dest, u32 size)
{
	memcpy(dest, &buffer[m_read_pos], size);
	m_read_pos += size_u32(size);
}

__fi void VU_Thread::ReadRegs(VIFregisters* dest)
{
	VIFregistersMTVU* src = (VIFregistersMTVU*)&buffer[m_read_pos];
	dest->cycle = src->cycle;
	dest->mode = src->mode;
	dest->num = src->num;
	dest->mask = src->mask;
	dest->itop = src->itop;
	dest->top = src->top;
	m_read_pos += size_u32(sizeof(VIFregistersMTVU));
}

__fi void VU_Thread::Write(u32 val)
{
	GetWritePtr()[0] = val;
	m_write_pos += 1;
}

__fi void VU_Thread::Write(const void* src, u32 size)
{
	memcpy(GetWritePtr(), src, size);
	m_write_pos += size_u32(size);
}

__fi void VU_Thread::WriteRegs(VIFregisters* src)
{
	VIFregistersMTVU* dest = (VIFregistersMTVU*)GetWritePtr();
	dest->cycle = src->cycle;
	dest->mode = src->mode;
	dest->num = src->num;
	dest->mask = src->mask;
	dest->top = src->top;
	dest->itop = src->itop;
	m_write_pos += size_u32(sizeof(VIFregistersMTVU));
}

// Returns Average number of vu Cycles from last 4 runs
// Used for vu cycle stealing hack
u32 VU_Thread::Get_vuCycles()
{
	return (vuCycles[0].load(std::memory_order_acquire) +
			vuCycles[1].load(std::memory_order_acquire) +
			vuCycles[2].load(std::memory_order_acquire) +
			vuCycles[3].load(std::memory_order_acquire)) >>
		   2;
}

void VU_Thread::Get_MTVUChanges()
{
	// Note: Atomic communication is with Gif_Unit.cpp Gif_HandlerAD_MTVU
	u32 interrupts = mtvuInterrupts.load(std::memory_order_relaxed);
	if (!interrupts)
		return;
	// vk-285-84: the E-bit flag now stays set between programs (mVUEBit sets it only when it's clear,
	// and it's cleared below only when there's a VU1 status bit for it to clear), so the line stays
	// shared instead of bouncing between the threads twice per program. The common case ends here.
	if (interrupts == InterruptFlagVUEBit && !(VU0.VI[REG_VPU_STAT].UL & 0xFF00))
		return;

	if (interrupts & InterruptFlagSignal)
	{
		std::atomic_thread_fence(std::memory_order_acquire);
		const u64 signal = gsSignal.load(std::memory_order_relaxed);
		// If load of signal was moved after clearing the flag, the other thread could write a new value before we load without noticing the double signal
		// Prevent that with release semantics
		mtvuInterrupts.fetch_and(~InterruptFlagSignal, std::memory_order_release);
		GUNIT_WARN("SIGNAL firing");
		const u32 signalMsk = (u32)(signal >> 32);
		const u32 signalData = (u32)signal;
		if (CSRreg.SIGNAL)
		{
			GUNIT_WARN("Queue SIGNAL");
			gifUnit.gsSIGNAL.queued = true;
			//DevCon.Warning("Firing pending signal");
			gifUnit.gsSIGNAL.data[0] = signalData;
			gifUnit.gsSIGNAL.data[1] = signalMsk;
		}
		else
		{
			CSRreg.SIGNAL = true;
			GSSIGLBLID.SIGID = (GSSIGLBLID.SIGID & ~signalMsk) | (signalData & signalMsk);

			if (!GSIMR.SIGMSK)
				gsIrq();
		}
	}
	if (interrupts & InterruptFlagFinish)
	{
		mtvuInterrupts.fetch_and(~InterruptFlagFinish, std::memory_order_relaxed);
		GUNIT_WARN("Finish firing");
		gifUnit.gsFINISH.gsFINISHFired = false;
		gifUnit.gsFINISH.gsFINISHPending = true;

		if (!gifUnit.checkPaths(false, true, true, true))
			Gif_FinishIRQ();
	}
	if (interrupts & InterruptFlagLabel)
	{
		mtvuInterrupts.fetch_and(~InterruptFlagLabel, std::memory_order_acquire);
		// If other thread updates gsLabel for a second interrupt, that's okay.  Worst case we think there's a label interrupt but gsLabel is 0
		// We do not want the exchange of gsLabel to move ahead of clearing the flag, or the other thread could add more work before we clear the flag, resulting in an update with the flag unset
		// acquire semantics should supply that guarantee
		const u64 label = gsLabel.exchange(0, std::memory_order_relaxed);
		GUNIT_WARN("LABEL firing");
		const u32 labelMsk = (u32)(label >> 32);
		const u32 labelData = (u32)label;
		GSSIGLBLID.LBLID = (GSSIGLBLID.LBLID & ~labelMsk) | (labelData & labelMsk);
	}
	if (interrupts & InterruptFlagVUEBit)
	{
		// vk-285-84: only clears VU1 status bits with Instant VU1 on (as before); the flag is left set
		// while there are none to clear (see above). With Instant VU1 under MTVU only the T-bit below
		// sets them.
		if (INSTANT_VU1 && (VU0.VI[REG_VPU_STAT].UL & 0xFF00))
		{
			mtvuInterrupts.fetch_and(~InterruptFlagVUEBit, std::memory_order_relaxed);
			VU0.VI[REG_VPU_STAT].UL &= ~0xFF00;
		}
		//DevCon.Warning("E-Bit registered %x", VU0.VI[REG_VPU_STAT].UL);
	}
	if (interrupts & InterruptFlagVUTBit)
	{
		// vk-285-84: an E-bit flag already seen above goes with it, so a stale one can't clear the
		// T-bit stop set here.
		mtvuInterrupts.fetch_and(~(InterruptFlagVUTBit | (interrupts & InterruptFlagVUEBit)), std::memory_order_relaxed);
		VU0.VI[REG_VPU_STAT].UL &= ~0xFF00;
		VU0.VI[REG_VPU_STAT].UL |= 0x0400;
		//DevCon.Warning("T-Bit registered %x", VU0.VI[REG_VPU_STAT].UL);
		hwIntcIrq(7);
	}
}

void VU_Thread::KickStart()
{
	m_kick_pending = false; // vk-285-84
	m_orbis_kicks++; // vk-285-90
#if defined(PCSX2_PS4_VM_BOOT)
	m_ps4_kick_pos = m_write_pos;
#endif
	semaEvent.NotifyOfWork();
}

// vk-285-84: see m_defer_kicks in MTVU.h. The VIF1 transfer (Vif_Transfer.cpp) brackets its packets with
// BeginKickBatch/EndKickBatch; WaitVU, WaitOnSize (KickStart), and MTGS's WaitGS, GenericStall and vsync
// queue waits flush a deferred kick before they wait. Needs proper testing.
__fi void VU_Thread::KickAfterWrite()
{
	if (m_defer_kicks)
		m_kick_pending = true;
	else
		KickStart();
}

void VU_Thread::FlushKick()
{
	if (m_kick_pending)
		KickStart();
}

bool VU_Thread::BeginKickBatch()
{
	const bool was = m_defer_kicks;
	m_defer_kicks = m_orbis_batch; // vk-285-90: refreshed per vsync (OrbisVsyncRefresh)
	return was;
}

void VU_Thread::OrbisVsyncRefresh()
{
	m_orbis_batch = g_orbis_mtvu_batch.load(std::memory_order_relaxed) != 0;
}

void VU_Thread::EndKickBatch(bool was_deferring)
{
	m_defer_kicks = was_deferring;
#if defined(PCSX2_PS4_VM_BOOT)
	// (AI-assisted) Without OrbisMTVUBatch a program's kick is never deferred, so what is pending here is data only
	// (OrbisDataKick). The VU1 thread can do nothing with it but unpack before the next program, whose kick covers
	// it, as does every wait on the VU1 or GS thread. A game that sends many tiny transfers (the title movie of
	// Silent Hill 2: ~20 for each 16x16 block) paid a locked add on a line the VU1 thread was spinning on for each.
	// Not for more than a small amount of data: then the VU1 thread had better start. A wrap of the ring makes the
	// difference negative, so very large, and kicks.
	if (!was_deferring && !m_orbis_batch && m_kick_pending && PS4WaitSkip::s_on.vu_data_kicks &&
		static_cast<u32>(m_write_pos - m_ps4_kick_pos) <= PS4WaitSkip::MAX_WAITING_VU_WORDS)
	{
		++PS4WaitSkip::s_count.vu_kicks_saved;
		return;
	}
#endif
	if (!was_deferring)
		FlushKick();
}

bool VU_Thread::IsDone()
{
	return GetReadPos() == GetWritePos();
}

__noinline void VU_Thread::WaitVU() // not inline: its return address tells who waited
{
	MTVU_LOG("MTVU - WaitVU!");
	FlushKick(); // vk-285-84: WaitForEmpty takes a spinning or sleeping thread as done
	const unsigned long long t0 = __builtin_ia32_rdtsc(); // eerec-281
	OrbisEEWaitScope orbis_wait(PS4EEWait::VU1); // vk-285-8
	semaEvent.WaitForEmpty();
	const unsigned long long ticks = __builtin_ia32_rdtsc() - t0;
	g_orbis_ee_waitvu_ticks += ticks;
	PS4EEWait::WaitedForVU1(__builtin_return_address(0), ticks);
}

void VU_Thread::ExecuteVU(u32 vu_addr, u32 vif_top, u32 vif_itop, u32 fbrst)
{
	MTVU_LOG("MTVU - ExecuteVU!");
#if defined(PCSX2_PS4_VM_BOOT)
	PS4WaitSkip::s_vif1_flushed = false;
#endif
	Get_MTVUChanges(); // Clear any pending interrupts
	ReserveSpace(5);
	{
		// vk-285-90: written through a local pointer; m_write_pos (which the stores might alias, as far as the
		// compiler knows) was reloaded after every Write.
		const s32 wp = m_write_pos;
		u32* p = &buffer[wp];
		p[0] = MTVU_VU_EXECUTE;
		p[1] = vu_addr;
		p[2] = vif_top;
		p[3] = vif_itop;
		p[4] = fbrst;
		m_write_pos = wp + 5;
	}
	CommitWritePos();
	// vk-285-90: the kick (a locked add on the semaphore state, which also waits for this thread's pending
	// stores to reach the cache) before the MTGS packet, so the ring stores just written drain with it and
	// the MTGS ring's stores drain in the background. The data packets before it (unpacks, memory and
	// register writes) no longer kick on their own: this kick covers them.
	KickAfterWrite(); // vk-285-84
	gifUnit.TransferGSPacketData(GIF_TRANS_MTVU, NULL, 0);
	// vk-285-84: the recent programs' cycles (four atomics the VU thread writes per program, so a
	// cross-core miss) are only used by the EE cycle skip and by Instant VU1 off.
	const u32 cycle_skip = EmuConfig.Speedhacks.EECycleSkip;
	const bool instant = INSTANT_VU1;
	u32 cycles = 4;
	if (cycle_skip || !instant)
	{
		cycles = std::max(Get_vuCycles(), 4u);
		const u32 skip_cycles = std::min(cycles, 3000u);
		cpuRegs.cycle += skip_cycles * cycle_skip;
		VU0.cycle += skip_cycles * cycle_skip;
	}
	Get_MTVUChanges();

	if (!instant)
	{
		// vk-285-75: OrbisVU1Speed scales the busy time (percent; 100 leaves it as counted).
		const u32 speed = g_orbis_vu1_speed.load(std::memory_order_relaxed);
		const u32 busy = (speed == 100 || speed == 0) ? cycles :
			std::max<u32>(4u, static_cast<u32>(static_cast<u64>(cycles) * 100u / speed));
		VU0.VI[REG_VPU_STAT].UL |= 0x100;
		CPU_INT(VU_MTVU_BUSY, busy);
	}
}

void VU_Thread::VifUnpack(vifStruct& _vif, VIFregisters& _vifRegs, const u8* data, u32 size)
{
	MTVU_LOG("MTVU - VifUnpack!");
	const u32 vif_copy_size = (u32)((uptr)&_vif.StructEnd - (uptr)&_vif.tag);
	const s32 words = 1 + size_u32(vif_copy_size) + size_u32(sizeof(VIFregistersMTVU)) + 1 + size_u32(size);
	ReserveSpace(words);
	{
		// vk-285-90: the same layout as Write/WriteRegs, through a local pointer.
		const s32 wp = m_write_pos;
		u32* p = &buffer[wp];
		p[0] = MTVU_VIF_UNPACK;
		p += 1;
		// PS5 port (vk-285-99): the VIF state from tag to StructEnd field by field, each read with the width
		// vifUnpackSetup has just written it (volatile, so the compiler doesn't merge the reads). memcpy read
		// the 30 bytes as two 16-byte loads, and a load that spans several recent stores can't take its value
		// from them: it waited for all of them to reach the cache, behind every older store in the queue
		// (the ring's). The same bytes, in the same places, as the VU thread's memcpy expects them.
		static_assert(offsetof(vifStruct, cmd) - offsetof(vifStruct, tag) == 16 &&
					  offsetof(vifStruct, StructEnd) - offsetof(vifStruct, tag) == 30, "vifStruct layout");
		{
			const auto rd32 = [](const auto& field) { return *reinterpret_cast<const volatile u32*>(&field); };
			const auto rd16 = [](const auto& field) { return static_cast<u32>(*reinterpret_cast<const volatile u16*>(&field)); };
			const auto rd8 = [](const auto& field) { return static_cast<u32>(*reinterpret_cast<const volatile u8*>(&field)); };
			p[0] = rd32(_vif.tag.addr);
			p[1] = rd32(_vif.tag.size);
			p[2] = rd32(_vif.tag.cmd);
			p[3] = rd16(_vif.tag.wl) | (rd16(_vif.tag.cl) << 16);
			p[4] = rd32(_vif.cmd);
			p[5] = rd32(_vif.pass);
			p[6] = rd32(_vif.cl);
			p[7] = rd8(_vif.usn) | (rd8(_vif.start_aligned) << 8);
		}
		p += size_u32(vif_copy_size);
		VIFregistersMTVU* regs = reinterpret_cast<VIFregistersMTVU*>(p);
		regs->cycle = _vifRegs.cycle;
		regs->mode = _vifRegs.mode;
		regs->num = _vifRegs.num;
		regs->mask = _vifRegs.mask;
		regs->top = _vifRegs.top;
		regs->itop = _vifRegs.itop;
		p += size_u32(sizeof(VIFregistersMTVU));
		p[0] = size;
		p += 1;
		OrbisCopy(p, data, size); // vk-285-98 (OrbisCopy.h)
		m_write_pos = wp + words;
	}
	CommitWritePos();
	OrbisDataKick(); // vk-285-90
	m_orbis_unpacks++;
#if defined(PCSX2_PS4_VM_BOOT)
	PS4WaitSkip::s_count.vu_unpacks_flushed += PS4WaitSkip::s_vif1_flushed;
#endif
}

#if defined(PCSX2_PS4_VM_BOOT)
// (AI-assisted) A short route for the packets that a game sends by the thousand while it only waits for them
// (PS4RunVif1WhileWaiting, R5900.cpp): a tag of a source chain with its two VIF codes, then its data. The title movie
// of Silent Hill 2 sends ~350,000 of them a second, most with a single unpack of 1 to 16 quadwords, and each went twice
// through vif1Interrupt, dmaGetAddr, vifTransfer and the code table.
// Called where vif1Interrupt would start its next step, at that step's cycle (PS4Vif1NextStep has just checked that
// nothing else is due). Takes a packet only if both its steps, and the start of the next one, come before anything else,
// and if it holds nothing but unpacks (whole ones) and register codes; changes nothing for a packet it leaves to
// vif1Interrupt. What it does take ends exactly as there: the same cycles, registers and records in the ring.
void VU_Thread::PS4Vif1SimplePackets()
{
	const PS4WaitSkip::Vif1Run& run = PS4WaitSkip::s_vif1_run;
	if (!run.active || !PS4WaitSkip::s_on.vif1_packets)
		return;

	// Nothing below changes any of these.
	constexpr u32 chcr_mask = 1u | (3u << 2) | (1u << 6) | (1u << 7) | (1u << 8); // DIR, MOD, TTE, TIE, STR
	constexpr u32 chcr_want = 1u | (static_cast<u32>(CHAIN_MODE) << 2) | (1u << 6) | (1u << 8);
	if ((vif1ch.chcr._u32 & chcr_mask) != chcr_want || vif1.dmamode != VIF_CHAIN_MODE || vif1.done || (vif1.inprogress & 1) ||
		vif1.cmd || vif1.pass || vif1.irq || vif1.vifstalled.enabled || vif1.irqoffset.enabled || vif1.waitforvu ||
		vif1.queued_program || nVif[1].bSize || !THREAD_VU1 || gifRegs.stat.APATH == 2 || !dmacRegs.ctrl.DMAE ||
		dmacRegs.ctrl.MFD == MFD_VIF1 || dmacRegs.ctrl.STD == STD_VIF1 ||
		vif1Regs.stat.test(VIF1_STAT_VGW | VIF1_STAT_VSS | VIF1_STAT_VIS | VIF1_STAT_VFS))
		return;

	constexpr u32 max_qwc = 64; // larger ones gain nothing here
	constexpr s32 record = 1 + 8 + sizeof(VIFregistersMTVU) / 4 + 1 + 1; // an unpack in the ring, without its data
	constexpr s32 max_words = (max_qwc * 4 + 2) + record * (max_qwc * 2 + 2); // the most that one packet can write
	constexpr s32 chunk = 4096;
	static_assert(chunk > max_words);

	struct State
	{
		u32 code, cycle, mode, mask, itops, base, ofst, tops;
		u32 unpacks, size_zero, dbf_clear, addr, cmd, usn, aligned;
	};
	State now = {vif1Regs.code, *reinterpret_cast<const u32*>(&vif1Regs.cycle), vif1Regs.mode, vif1Regs.mask, vif1Regs.itops,
		vif1Regs.base, vif1Regs.ofst, vif1Regs.tops};
	const u32 itop = vif1Regs.itop, top = vif1Regs.top;
	const u32 tag_wl_cl = static_cast<u32>(vif1.tag.wl) | (static_cast<u32>(vif1.tag.cl) << 16);
	const u32 ram = Ps2MemSize::ExposedRam;
	const bool prefetch_ring = g_orbis_pfw.load(std::memory_order_relaxed) != 0;
	u32 tadr = vif1ch.tadr, madr = 0, tag0 = 0, packets = 0;
	s64 cycle = static_cast<s64>(cpuRegs.cycle);
	s32 written = 0, room = 0; // words of the ring after m_write_pos: with finished records, and free without a wrap or a wait

	const auto commit = [&]() {
		if (written == 0)
			return;
		m_write_pos += written;
		written = room = 0;
		CommitWritePos();
		OrbisDataKick();
		EndKickBatch(m_defer_kicks);
	};

	for (;;)
	{
		// The tag, as in vif1SetupTransfer and hwDmacSrcChainWithStack.
		const u32 tag_at = tadr & 0x1ffffff0;
		if ((tadr & 0x80000000) || tag_at >= ram)
			break;
		const u32* const tag = reinterpret_cast<const u32*>(&eeMem->Main[tag_at]);
		const u32 qwc = tag[0] & 0xffff, id = (tag[0] >> 28) & 7;
		if (qwc - 1 >= max_qwc)
			break;
		u32 from, next;
		if (id == TAG_REF)
			from = tag[1], next = tadr + 16;
		else if (id == TAG_CNT)
			from = tadr + 16, next = from + qwc * 16;
		else if (id == TAG_NEXT)
			from = tadr + 16, next = tag[1];
		else
			break;
		const u32 data_at = from & 0x1ffffff0;
		if ((from & 0x80000000) || data_at >= ram || qwc * 16 >= ram - data_at)
			break;

		// The tag takes 1 cycle and its half quadword of codes 2 (vifTransfer counts whole ones), the data 2 a quadword.
		const s64 after = cycle + 1 + ((4 * BIAS) >> 2) + ((qwc * 4 * BIAS) >> 2);
		if (after >= run.other || after > run.latest)
			break;

		if (room - written < max_words)
		{
			commit();
			if (m_write_pos + chunk > m_orbis_ring_limit - 1)
				break;
			if (m_cached_read_pos > m_write_pos && m_cached_read_pos <= m_write_pos + chunk + _4kb)
			{
				m_cached_read_pos = GetReadPos();
				if (m_cached_read_pos > m_write_pos && m_cached_read_pos <= m_write_pos + chunk + _4kb)
					break;
			}
			room = chunk;
		}

		// The codes, as in vifTransferLoop: first the tag's two words, then the data.
		State s = now;
		const u32* const data = reinterpret_cast<const u32*>(&eeMem->Main[data_at]);
		const u32* w = tag + 2;
		u32 left = 2;
		bool in_tag = true, simple = true;
		u32* out = &buffer[m_write_pos + written];
		const auto to_data = [&]() {
			if (left == 0 && in_tag)
				in_tag = false, w = data, left = qwc * 4;
		};
		for (; left != 0; to_data())
		{
			const u32 code = *w++, cmd = code >> 24;
			const u32 aligned = 4 - ((left - 1) & 3);
			left--;
			s.code = code;
			if (cmd == 0x00) // NOP
				continue;
			if (cmd == 0x01) // STCYCL
				s.cycle = code & 0xffff;
			else if (cmd == 0x02) // OFFSET
				s.dbf_clear = 1, s.ofst = code & 0x3ff, s.tops = s.base;
			else if (cmd == 0x03) // BASE
				s.base = code & 0x3ff;
			else if (cmd == 0x04) // ITOP
				s.itops = code & 0x3ff;
			else if (cmd == 0x05) // STMOD
				s.mode = code & 3;
			else if (cmd == 0x20) // STMASK
			{
				to_data();
				if (left == 0)
				{
					simple = false;
					break;
				}
				s.mask = *w++;
				left--;
				s.size_zero = 1;
			}
			else if (cmd >= 0x60 && cmd < 0x80 && nVifT[cmd & 15] != 0) // UNPACK: vifUnpackSetup and nVifUnpack
			{
				const u32 num = ((code >> 16) & 0xff) ? ((code >> 16) & 0xff) : 256;
				const u32 cl = s.cycle & 0xff, wl = ((s.cycle >> 8) & 0xff) ? ((s.cycle >> 8) & 0xff) : 256;
				const u32 vectors = wl <= cl ? num : cl * (num / wl) + std::min(num % wl, cl);
				const u32 size = (vectors * nVifT[cmd & 15] + 3) / 4;
				to_data();
				if (in_tag || size == 0 || size > left) // its data has to be here as a whole
				{
					simple = false;
					break;
				}
				s.usn = (code >> 14) & 1;
				s.addr = ((code + ((code & 0x8000) ? s.tops : 0)) << 4) & 0x3ff0;
				s.cmd = cmd;
				s.aligned = aligned;
				s.unpacks++;
				s.size_zero = 1;
				// The record, as VifUnpack writes it.
				out[0] = MTVU_VIF_UNPACK;
				out[1] = s.addr;
				out[2] = size;
				out[3] = cmd;
				out[4] = tag_wl_cl;
				out[5] = cmd;
				out[6] = 1; // pass
				out[7] = 0; // cl
				out[8] = s.usn | (aligned << 8);
				VIFregistersMTVU* const regs = reinterpret_cast<VIFregistersMTVU*>(out + 9);
				*reinterpret_cast<u32*>(&regs->cycle) = s.cycle;
				regs->mode = s.mode;
				regs->num = num;
				regs->mask = s.mask;
				regs->itop = itop;
				regs->top = top;
				out += 9 + sizeof(VIFregistersMTVU) / 4;
				*out++ = size * 4 + 4; // one word more than the data, as nVifUnpack asks for
				OrbisCopy(out, w, size * 4 + 4);
				out += size + 1;
				w += size;
				left -= size;
			}
			else
			{
				simple = false;
				break;
			}
		}
		if (!simple)
			break;

		now = s;
		const s32 before = m_write_pos + written;
		written = static_cast<s32>(out - &buffer[m_write_pos]);
		if (prefetch_ring) // as in ReserveSpace
		{
			const s32 to = std::min<s32>(m_write_pos + written + 256, m_orbis_ring_limit);
			for (s32 at = (before + 256) & ~15; at < to; at += 16)
				__builtin_prefetch(&buffer[at], 1, 3);
		}
		cycle = after;
		madr = from + qwc * 16;
		tadr = next;
		tag0 = tag[0];
		packets++;
		g_orbis_vif1_tag_ids[id]++;
		if (written >= static_cast<s32>(PS4WaitSkip::MAX_WAITING_VU_WORDS))
			commit();

		// The next tag, and the data of the one after it: a chain of REF tags reads all over the memory.
		if (const u32 at = next & 0x1ffffff0; at < ram - 64)
		{
			const u32* const ahead = reinterpret_cast<const u32*>(&eeMem->Main[at]);
			_mm_prefetch(reinterpret_cast<const char*>(ahead + 8), _MM_HINT_T0);
			if (id == TAG_REF && ((ahead[4] >> 28) & 7) == TAG_REF && (ahead[5] & 0x1ffffff0) < ram)
				_mm_prefetch(reinterpret_cast<const char*>(&eeMem->Main[ahead[5] & 0x1ffffff0]), _MM_HINT_T0);
		}
	}
	if (packets == 0)
		return;
	commit();

	vif1Regs.code = now.code;
	*reinterpret_cast<u32*>(&vif1Regs.cycle) = now.cycle;
	vif1Regs.mode = now.mode;
	vif1Regs.mask = now.mask;
	vif1Regs.itops = now.itops;
	vif1Regs.base = now.base;
	vif1Regs.ofst = now.ofst;
	vif1Regs.tops = now.tops;
	u32 stat = vif1Regs.stat._u32 | VPS_TRANSFERRING;
	stat &= ~(static_cast<u32>(VIF1_STAT_ER1) | static_cast<u32>(VIF1_STAT_FQC) | (now.dbf_clear ? static_cast<u32>(VIF1_STAT_DBF) : 0u));
	vif1Regs.stat._u32 = stat;
	if (now.size_zero)
		vif1.tag.size = 0;
	if (now.unpacks != 0)
	{
		vif1Regs.num = 0;
		vif1.unpackcalls += now.unpacks;
		vif1.tag.addr = now.addr;
		vif1.tag.cmd = now.cmd;
		vif1.cl = 0;
		vif1.usn = static_cast<u8>(now.usn);
		vif1.start_aligned = static_cast<u8>(now.aligned);
		m_orbis_unpacks += now.unpacks;
		if (PS4WaitSkip::s_vif1_flushed)
			PS4WaitSkip::s_count.vu_unpacks_flushed += now.unpacks;
	}
	vif1.vifpacketsize = 0;
	vif1.irqoffset.value = 0;
	vif1ch.chcr._u32 = (vif1ch.chcr._u32 & 0xffffu) | (tag0 & 0xffff0000u);
	vif1ch.madr = madr;
	vif1ch.qwc = 0;
	vif1ch.tadr = tadr;
	cpuRegs.cycle = static_cast<u64>(cycle);
	g_orbis_ee_vif1ints.store(g_orbis_ee_vif1ints.load(std::memory_order_relaxed) + packets * 2, std::memory_order_relaxed);
	PS4WaitSkip::s_count.vif1_steps += packets * 2;
	PS4WaitSkip::s_count.vif1_in_place += packets * 2;
	PS4WaitSkip::s_count.vif1_packets += packets;
}
#endif

void VU_Thread::WriteMicroMem(u32 vu_micro_addr, const void* data, u32 size)
{
	MTVU_LOG("MTVU - WriteMicroMem!");
#if defined(PCSX2_PS4_VM_BOOT)
	PS4WaitSkip::s_vif1_flushed = true;
#endif
	ReserveSpace(3 + size_u32(size));
	Write(MTVU_VU_WRITE_MICRO);
	Write(vu_micro_addr);
	Write(size);
	Write(data, size);
	CommitWritePos();
	OrbisDataKick(); // vk-285-90
}

void VU_Thread::WriteDataMem(u32 vu_data_addr, const void* data, u32 size)
{
	MTVU_LOG("MTVU - WriteDataMem!");
	ReserveSpace(3 + size_u32(size));
	Write(MTVU_VU_WRITE_DATA);
	Write(vu_data_addr);
	Write(size);
	Write(data, size);
	CommitWritePos();
	OrbisDataKick(); // vk-285-90
}

void VU_Thread::WriteVIRegs(REG_VI* viRegs)
{
	MTVU_LOG("MTVU - WriteRegs!");
	ReserveSpace(1 + size_u32(32));
	Write(MTVU_VU_WRITE_VIREGS);
	Write(viRegs, size_u32(32));
	CommitWritePos();
	OrbisDataKick(); // vk-285-90
}

void VU_Thread::WriteVFRegs(VECTOR* vfRegs)
{
	MTVU_LOG("MTVU - WriteRegs!");
	ReserveSpace(1 + size_u32(32*4));
	Write(MTVU_VU_WRITE_VFREGS);
	Write(vfRegs, size_u32(32*4));
	CommitWritePos();
	OrbisDataKick(); // vk-285-90
}

void VU_Thread::WriteCol(vifStruct& _vif)
{
	MTVU_LOG("MTVU - WriteCol!");
	ReserveSpace(1 + size_u32(sizeof(_vif.MaskCol)));
	Write(MTVU_VIF_WRITE_COL);
	Write(&_vif.MaskCol, sizeof(_vif.MaskCol));
	CommitWritePos();
	OrbisDataKick(); // vk-285-90
}

void VU_Thread::WriteRow(vifStruct& _vif)
{
	MTVU_LOG("MTVU - WriteRow!");
	ReserveSpace(1 + size_u32(sizeof(_vif.MaskRow)));
	Write(MTVU_VIF_WRITE_ROW);
	Write(&_vif.MaskRow, sizeof(_vif.MaskRow));
	CommitWritePos();
	OrbisDataKick(); // vk-285-90
}
