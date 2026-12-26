// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

// (AI-assisted) Less host time for the moments in which the PS2's main processor only waits.
// Measured in the title movie of Silent Hill 2 (SLES-51156): about 570,000 event tests a second, 42% of them
// forced by a system call or an "interrupts on" with no interrupt waiting, and 35% in the loop that waits for
// the picture transfer (VIF1). Each part below has its own marker file to switch it off, and is counted.
// Needs proper testing on other games.

#include <cstdint>

namespace PS4WaitSkip
{
	struct Settings
	{
		bool status_events = false; // no event test after ERET, EI or a Status write when nothing waits for it
		bool vif1_wait = false; // VIF1 steps in place while the EE polls that transfer's STR bit
		bool ipu_wait = false; // to the next event while the EE polls a busy IPU
		bool idle_threads = false; // to the next event when all threads only hand over to each other
		bool vif1_run = false; // with vif1_wait: a VIF1 step goes straight on to the next one (Vif1Run)
		bool vu_data_kicks = false; // data alone does not wake the VU1 thread (VU_Thread::EndKickBatch)
		bool vu_entry_cache = false; // recent lookups of VU programs are remembered (mVUexecute, microVU_Execute.inl)
		bool light_events = false; // an event test that only comes for a DMA step does just that step (PS4LightEventTest)
		bool vu0_short = false; // a VU0 program is started and ended by one function (PS4RunVu0, microVU.cpp)
		bool iop_idle = false; // a turn of the IOP that stays in its idle loop is only added up (recExecuteBlock, iR3000A.cpp)
		bool vu1_reg_reads = false; // a VU0 program's read of VU1's registers only waits for VU1 where it can matter (mVUaddrFix)
		bool call_returns = false; // the game's calls and returns are real CALL and RET (ReturnStackPS4.inl)
		bool vif1_packets = false; // with vif1_run: simple packets by a short route (VU_Thread::PS4Vif1SimplePackets)
	};

	struct Counters
	{
		std::uint64_t status_skips = 0, status_kept = 0;
		std::uint64_t vif1_waits = 0, vif1_steps = 0;
		std::uint64_t ipu_skips = 0, ipu_cycles = 0;
		std::uint64_t yields = 0, yield_skips = 0, yield_cycles = 0;
		std::uint64_t vif1_in_place = 0; // part of vif1_steps
		std::uint64_t vu_kicks_saved = 0;
		u64 vu_unpacks_flushed = 0; // unpacks to VU1 after a FLUSH code, so the game itself waited for the last VU1 program first
		std::uint64_t light_events = 0; // not part of the event tests counted by g_orbis_ee_evtests
		std::uint64_t vif1_packets = 0; // two of vif1_steps each
		std::uint64_t vu0_starts = 0, vu0_at_once = 0, vu0_runs = 0; // at_once: done within the first few cycles; runs: also going on
		std::uint64_t iop_turns = 0, iop_idle_turns = 0;
		std::uint64_t vu1_reg_reads = 0, vu1_no_reg_reads = 0; // reads by VU0 without a wait: constant registers, addresses that are no register
		std::uint64_t due[33] = {}; // only with vm-profile-ee: event tests by the DMA or unit due (EE_EventType); 32 = none of them
	};

	// While PS4RunVif1WhileWaiting (R5900.cpp) runs the steps of a VIF1 transfer: what it found before the step.
	// A step that only asks for the next one (vif1Interrupt) may go on in place as long as this still holds.
	inline bool s_vif1_flushed = false; // a FLUSH code or a new VU1 program came since the last VU1 program was started (only counted: vu_unpacks_flushed)

	struct Vif1Run
	{
		bool active = false;
		std::uint32_t interrupts = 0; // cpuRegs.interrupt during a step
		std::int64_t other = 0; // when something else is due; also cpuRegs.nextEventCycle during a step
		std::int64_t latest = 0; // the EE's own time-out
	};

	// The most data (32-bit words in the VU1 thread's ring, headers included) that waits for a program without a
	// wake-up. More than this and the VU1 thread starts on it early, as it did for every packet.
	static constexpr std::uint32_t MAX_WAITING_VU_WORDS = 1024;

	// Polling of a busy device: true when the EE has read it several times in a row with nothing else in between,
	// so that the time until the next event can be skipped. Programs count these reads to notice a device that
	// hangs; the number of skips in a row is limited so that such a time-out does not take much longer.
	class BusyPoll
	{
	public:
		static constexpr std::uint64_t MAX_GAP = 64; // cycles between two reads of one loop
		static constexpr std::uint32_t MIN_READS = 8;
		static constexpr std::uint32_t MAX_SKIPS = 64;

		bool Read(std::uint64_t cycle, std::uint64_t next_event)
		{
			if (cycle < m_last || cycle - m_last > MAX_GAP)
				m_reads = m_skips = 0;
			m_last = cycle;
			if (m_reads < MIN_READS)
			{
				++m_reads;
				return false;
			}
			if (next_event <= cycle || m_skips >= MAX_SKIPS)
				return false;
			++m_skips;
			m_last = next_event;
			return true;
		}

	private:
		std::uint64_t m_last = 0;
		std::uint32_t m_reads = 0, m_skips = 0;
	};

	// Threads that hand the processor over (RotateThreadReadyQueue) in turn. When a whole round changed nothing
	// (every thread came back quickly, to the same place, with the same saved registers) and no interrupt or DMA
	// happened meanwhile, only the next event can end the waiting. A wrong guess costs little: the threads still
	// get a turn at every event, and the first change ends the skipping.
	class IdleThreads
	{
	public:
		static constexpr std::uint64_t MAX_TURN = 2048; // cycles; a longer turn did real work
		static constexpr std::uint32_t SLOTS = 8;

		// Something happened that a waiting thread may be waiting for.
		void Changed() { m_same = 0; }

		// One hand-over. True when the time until the next event can be skipped.
		bool Yield(std::uint64_t cycle, std::uint32_t pc, std::uint32_t sp, std::uint64_t registers)
		{
			const std::uint64_t turn = cycle - m_last_cycle;
			m_last_cycle = cycle;
			++m_index;

			Slot* slot = &m_slots[0];
			for (Slot& candidate : m_slots)
			{
				if (candidate.index != 0 && candidate.pc == pc && candidate.sp == sp)
				{
					slot = &candidate;
					break;
				}
				if (candidate.index < slot->index)
					slot = &candidate; // the one not seen for the longest time
			}
			const bool known = slot->index != 0 && slot->pc == pc && slot->sp == sp;
			const std::uint64_t round = m_index - slot->index;
			const bool same = known && slot->registers == registers && turn <= MAX_TURN;
			*slot = {m_index, registers, pc, sp};
			if (!same)
			{
				m_same = 0;
				return false;
			}
			return ++m_same > round;
		}

		// The skipped time is not part of the next thread's turn.
		void Skipped(std::uint64_t cycle) { m_last_cycle = cycle; }

	private:
		struct Slot
		{
			std::uint64_t index = 0, registers = 0;
			std::uint32_t pc = 0, sp = 0;
		};
		Slot m_slots[SLOTS] = {};
		std::uint64_t m_index = 0, m_same = 0, m_last_cycle = 0;
	};

	extern Settings s_on;
	extern Counters s_count;
	extern BusyPoll s_ipu;
	extern IdleThreads s_threads;
	extern Vif1Run s_vif1_run;
} // namespace PS4WaitSkip
