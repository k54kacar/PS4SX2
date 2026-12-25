// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) The game's calls and returns as real CALL and RET instructions (off with /data/PS4SX2/vm-no-call-returns).
//
// Every JR ra used to end in the one indirect jump of DispatcherReg. The PS4's processor can hardly guess where that jump
// goes: while shooting in 24 The Game the first bytes of blocks behind a call took 50 ms per second of the game, those at
// the start of a function (reached by a direct jump) 10. Now a JAL or JALR pushes the PS2 address behind the call and
// CALLs the function's block; JR ra compares and RETs, which the processor predicts with its own stack of returns.
//
// One call is 16 bytes on the EE thread's stack, so blocks always run with the same alignment:
//   [rsp]      where RET goes: code that drops the entry and jumps to the block behind the call
//   [rsp + 8]  the PS2 address behind the call
// That code is right for every way of getting to this PS2 address, so an entry may be used whenever the address matches.
// It is never needed: when nothing matches (other thread, longjmp), all entries are forgotten and DispatcherReg does it.
//
// Included by iR5900.cpp. Dolphin does the same for the GameCube ("BLR optimization").

namespace PS4ReturnStack
{
	static constexpr int ENTRY = 16;
	static constexpr int DEEPER = 4; // entries below the first that a return looks at; an interrupt can leave some behind
	static constexpr int ROOM = 1024 * 1024; // of the 16 MB stack; only checked at event tests, at most ~150 KB further on

	struct State
	{
		uptr base = 0; // rsp without any entries
		uptr limit = ~static_cast<uptr>(0); // below this all entries are forgotten
		u32 misses = 0, forgotten = 0; // for the log
	};
	static State s_state;
	static bool s_on = false; // read when the translated code is thrown away
	static const void* s_miss = nullptr;

	// The translated code is gone, so nothing may return to it.
	static void Forget() { s_state.limit = ~static_cast<uptr>(0); }

	static void EmitForget()
	{
		xMOV(rsp, ptr64[&s_state.base]);
		xLEA(rax, ptr64[rsp - ROOM]);
		xMOV(ptr64[&s_state.limit], rax);
	}

	// On entering translated code, with an aligned stack: entries that match no address, as deep as EmitMiss looks.
	static void EmitEnter()
	{
		for (int i = 0; i < DEEPER + 1; i++)
		{
			xPUSH(0xffffffffu);
			xPUSH(0xffffffffu);
		}
		xMOV(ptr64[&s_state.base], rsp);
		EmitForget();
	}

	// After a function that may have called Forget, or once in a while against a stack that only grows.
	static void EmitCheck()
	{
		xCMP(rsp, ptr64[&s_state.limit]);
		xForwardJAE8 fine;
		EmitForget();
		fine.SetTarget();
	}

	// cpuRegs.pc is where to go. RET if that is the address of the last call, otherwise it goes on behind this code.
	static void EmitTryReturn()
	{
		xMOV(eax, ptr32[&cpuRegs.pc]);
		xCMP(eax, ptr32[rsp + 8]);
		xForwardJNE8 other;
		xRET();
		other.SetTarget();
	}

	// A return that is not to the last call.
	static void EmitMiss(const void* dispatcher)
	{
		s_miss = xGetPtr();
		xADD(ptr32[&s_state.misses], 1);
		xMOV(eax, ptr32[&cpuRegs.pc]);
		for (int i = 1; i <= DEEPER; i++)
		{
			xCMP(eax, ptr32[rsp + i * ENTRY + 8]);
			xForwardJNE8 other;
			xADD(rsp, i * ENTRY);
			xRET();
			other.SetTarget();
		}
		xADD(ptr32[&s_state.forgotten], 1);
		xMOV(rsp, ptr64[&s_state.base]);
		xJMP(dispatcher);
	}

	// The three below end a block. The flags are those of cycle - nextEventCycle: negative when no event is due.

	// JR ra
	static void EmitReturn(const void* event)
	{
		xJcc(Jcc_Unsigned, event);
		xMOV(eax, ptr32[&cpuRegs.pc]);
		xCMP(eax, ptr32[rsp + 8]);
		xJcc(Jcc_NotEqual, s_miss);
		xRET();
	}

	// Behind the CALL: where the return comes in, and the call for when an event is due.
	template <typename LinkFunction>
	static void EmitBehindCall(u32 return_pc, s32* event_jump, const void* event, const LinkFunction& link)
	{
		const u8* const back = xGetPtr();
		xADD(rsp, 8);
		link(return_pc, xJcc32());
		*event_jump = static_cast<s32>(xGetPtr() - reinterpret_cast<u8*>(event_jump + 1));
		xCALL(event); // DispatcherEvent goes on with the function itself
		xJMP(back);
	}

	// JAL. link(address, displacement) connects a jump or call to the block of a PS2 address, now and whenever it changes.
	template <typename LinkFunction>
	static void EmitCall(u32 target_pc, u32 return_pc, const void* event, const LinkFunction& link)
	{
		xPUSH(return_pc); // keeps the flags
		s32* const event_jump = xJcc32(Jcc_Unsigned);
		xWrite8(0xe8); // CALL
		xWrite32(0);
		link(target_pc, reinterpret_cast<s32*>(xGetPtr()) - 1);
		EmitBehindCall(return_pc, event_jump, event, link);
	}

	// JALR ra: the function's address is in cpuRegs.pc.
	template <typename LinkFunction>
	static void EmitCallReg(u32 return_pc, const void* event, const LinkFunction& link)
	{
		xPUSH(return_pc);
		s32* const event_jump = xJcc32(Jcc_Unsigned);
		xMOV(eax, ptr32[&cpuRegs.pc]); // as in DispatcherReg
		xMOV(edx, eax);
		xSHR(eax, 16);
		xMOV(rcx, ptrNative[xComplexAddress(rcx, recLUT, rax * wordsize)]);
		xCALL(ptrNative[rdx * (wordsize / 4) + rcx]);
		EmitBehindCall(return_pc, event_jump, event, link);
	}
} // namespace PS4ReturnStack
