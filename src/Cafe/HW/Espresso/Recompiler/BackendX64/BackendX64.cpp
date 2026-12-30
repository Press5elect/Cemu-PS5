#include "Cafe/HW/Espresso/PPCState.h"
#include "Cafe/HW/Espresso/Interpreter/PPCInterpreterInternal.h"
#include "Cafe/HW/Espresso/Interpreter/PPCInterpreterHelper.h"
#include "../PPCRecompiler.h"
#include "../PPCRecompilerIml.h"
#include "BackendX64.h"
#include "Cafe/OS/libs/coreinit/coreinit_Time.h"
#include "util/MemMapper/MemMapper.h"
#include "Common/cpu_features.h"
#include <boost/container/static_vector.hpp>

#if defined(__PROSPERO__) || defined(CEMU_PS5_ABI_ON_HOST)
// PS5: the host functions are SysV (no ms_abi on x86_64-sie-ps5): the generated code calls them through a
// Microsoft-to-SysV thunk, made on first use (src/platform/ps5/cpu/AbiThunks.cpp)
uint64 CemuPS5_AbiThunk(uint64 target);
#define PPCREC_HOST_CALL_TARGET(F) CemuPS5_AbiThunk((uint64)(F))
#else
#define PPCREC_HOST_CALL_TARGET(F) ((uint64)(F))
#endif

static x86Assembler64::GPR32 _reg32(IMLReg physReg)
{
	cemu_assert_debug(physReg.GetRegFormat() == IMLRegFormat::I32);
	IMLRegID regId = physReg.GetRegID();
	cemu_assert_debug(regId < 16);
	return (x86Assembler64::GPR32)regId;
}

static uint32 _reg64(IMLReg physReg)
{
	cemu_assert_debug(physReg.GetRegFormat() == IMLRegFormat::I64);
	IMLRegID regId = physReg.GetRegID();
	cemu_assert_debug(regId < 16);
	return regId;
}

uint32 _regF64(IMLReg physReg)
{
	cemu_assert_debug(physReg.GetRegFormat() == IMLRegFormat::F64);
	IMLRegID regId = physReg.GetRegID();
	cemu_assert_debug(regId >= IMLArchX86::PHYSREG_FPR_BASE && regId < IMLArchX86::PHYSREG_FPR_BASE+16);
	regId -= IMLArchX86::PHYSREG_FPR_BASE;
	return regId;
}

static x86Assembler64::GPR8_REX _reg8(IMLReg physReg)
{
	cemu_assert_debug(physReg.GetRegFormat() == IMLRegFormat::I32); // for now these are represented as 32bit
	return (x86Assembler64::GPR8_REX)physReg.GetRegID();
}

static x86Assembler64::GPR32 _reg32_from_reg8(x86Assembler64::GPR8_REX regId)
{
	return (x86Assembler64::GPR32)regId;
}

static x86Assembler64::GPR8_REX _reg8_from_reg32(x86Assembler64::GPR32 regId)
{
	return (x86Assembler64::GPR8_REX)regId;
}

static x86Assembler64::GPR8_REX _reg8_from_reg64(uint32 regId)
{
	return (x86Assembler64::GPR8_REX)regId;
}

static x86Assembler64::GPR64 _reg64_from_reg32(x86Assembler64::GPR32 regId)
{
	return (x86Assembler64::GPR64)regId;
}

X86Cond _x86Cond(IMLCondition imlCond)
{
	switch (imlCond)
	{
	case IMLCondition::EQ:
		return X86_CONDITION_Z;
	case IMLCondition::NEQ:
		return X86_CONDITION_NZ;
	case IMLCondition::UNSIGNED_GT:
		return X86_CONDITION_NBE;
	case IMLCondition::UNSIGNED_LT:
		return X86_CONDITION_B;
	case IMLCondition::SIGNED_GT:
		return X86_CONDITION_NLE;
	case IMLCondition::SIGNED_LT:
		return X86_CONDITION_L;
	default:
		break;
	}
	cemu_assert_suspicious();
	return X86_CONDITION_Z;
}

X86Cond _x86CondInverted(IMLCondition imlCond)
{
	switch (imlCond)
	{
	case IMLCondition::EQ:
		return X86_CONDITION_NZ;
	case IMLCondition::NEQ:
		return X86_CONDITION_Z;
	case IMLCondition::UNSIGNED_GT:
		return X86_CONDITION_BE;
	case IMLCondition::UNSIGNED_LT:
		return X86_CONDITION_NB;
	case IMLCondition::SIGNED_GT:
		return X86_CONDITION_LE;
	case IMLCondition::SIGNED_LT:
		return X86_CONDITION_NL;
	default:
		break;
	}
	cemu_assert_suspicious();
	return X86_CONDITION_Z;
}

X86Cond _x86Cond(IMLCondition imlCond, bool condIsInverted)
{
	if (condIsInverted)
		return _x86CondInverted(imlCond);
	return _x86Cond(imlCond);
}

/*
* Remember current instruction output offset for reloc
* The instruction generated after this method has been called will be adjusted
*/
void PPCRecompilerX64Gen_rememberRelocatableOffset(x64GenContext_t* x64GenContext, void* extraInfo = nullptr)
{
	x64GenContext->relocateOffsetTable2.emplace_back(x64GenContext->emitter->GetWriteIndex(), extraInfo);
}

void PPCRecompilerX64Gen_redirectRelativeJump(x64GenContext_t* x64GenContext, sint32 jumpInstructionOffset, sint32 destinationOffset)
{
	uint8* instructionData = x64GenContext->emitter->GetBufferPtr() + jumpInstructionOffset;
	x64GenContext->m_localJumps.emplace_back(jumpInstructionOffset, destinationOffset);
	if (instructionData[0] == 0x0F && (instructionData[1] >= 0x80 && instructionData[1] <= 0x8F))
	{
		// far conditional jump
		*(uint32*)(instructionData + 2) = (destinationOffset - (jumpInstructionOffset + 6));
	}
	else if (instructionData[0] >= 0x70 && instructionData[0] <= 0x7F)
	{
		// short conditional jump
		sint32 distance = (sint32)((destinationOffset - (jumpInstructionOffset + 2)));
		cemu_assert_debug(distance >= -128 && distance <= 127);
		*(uint8*)(instructionData + 1) = (uint8)distance;
	}
	else if (instructionData[0] == 0xE9 || instructionData[0] == 0xE8)
	{
		*(uint32*)(instructionData + 1) = (destinationOffset - (jumpInstructionOffset + 5));
	}
	else if (instructionData[0] == 0xEB)
	{
		sint32 distance = (sint32)((destinationOffset - (jumpInstructionOffset + 2)));
		cemu_assert_debug(distance >= -128 && distance <= 127);
		*(uint8*)(instructionData + 1) = (uint8)distance;
	}
	else
	{
		assert_dbg();
	}
}

void* ATTR_MS_ABI PPCRecompiler_virtualHLE(PPCInterpreter_t* hCPU, uint32 hleFuncId)
{
	void* prevRSPTemp = hCPU->rspTemp;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	const PS5LibCallToken ps5Call = PPCInterpreter_ps5LibCallBegin(hCPU);
#endif
	if( hleFuncId == 0xFFD0 )
	{
		hCPU->remainingCycles -= 500; // let subtract about 500 cycles for each HLE call
		hCPU->gpr[3] = 0;
		PPCInterpreter_nextInstruction(hCPU);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		PPCInterpreter_ps5LibCallEnd(ps5Call, hCPU);
#endif
		return hCPU;
	}
	else
	{
		auto hleCall = PPCInterpreter_getHLECall(hleFuncId);
		cemu_assert(hleCall != nullptr);
		hleCall(hCPU);
	}
	hCPU->rspTemp = prevRSPTemp;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// PS5: a guest thread has one instance for its whole life (OSHostThread), whichever core it is on after the call,
	// so there is no need to ask for it: a thread_local is a call into the runtime on the console
	cemu_assert_debug(PPCInterpreter_getCurrentInstance() == hCPU);
	PPCInterpreter_ps5LibCallEnd(ps5Call, hCPU);
	return hCPU;
#else
	return PPCInterpreter_getCurrentInstance();
#endif
}

// The recompiled code calls and returns through ppcRecompilerDirectJumpTable, by the game's address. A plain jump would do for both, but
// the processor then has to guess where a function that is called from several places returns to. It foresees that for CALL and RET, which
// have to come in pairs for it. So a call is a CALL to a few instructions behind the function's code, which take the return address off
// the stack again and jump to the function. A return puts the address the table has on the stack and takes it from there with RET: where
// it goes never depends on what the CALL left, only the guess does.
// The return address is taken off with POP: the processor (Zen 2) hands a value from a store on to a later load of the same [RSP+n] at
// once, but it loses track of what is where when anything else than PUSH, POP, CALL and RET changes RSP. The guest's registers are there.
static void PPCRecompilerX64Gen_emitCall(x64GenContext_t* x64GenContext, std::function<void(x64GenContext_t*)> emitJump)
{
	const uint32 callOffset = x64GenContext->emitter->GetWriteIndex();
	x64Gen_writeU8(x64GenContext, 0xE8); // CALL rel32
	x64Gen_writeU32(x64GenContext, 0);
	x64GenContext->m_coldCode.emplace_back([callOffset, emitJump = std::move(emitJump)](x64GenContext_t* x64GenContext) {
		PPCRecompilerX64Gen_redirectRelativeJump(x64GenContext, callOffset, x64GenContext->emitter->GetWriteIndex());
		x64Gen_pop_reg64(x64GenContext, REG_RESV_TEMP);
		emitJump(x64GenContext);
	});
}

// JMP [R15+RDX*(8/4)+offset], RDX is the instruction pointer
static void PPCRecompilerX64Gen_emitJumpToRDX(x64GenContext_t* x64GenContext)
{
	x64Gen_writeU8(x64GenContext, 0x41);
	x64Gen_writeU8(x64GenContext, 0xFF);
	x64Gen_writeU8(x64GenContext, 0xA4);
	x64Gen_writeU8(x64GenContext, 0x57);
	x64Gen_writeU32(x64GenContext, (uint32)offsetof(PPCRecompilerInstanceData_t, ppcRecompilerDirectJumpTable));
}

// the same as a return
static void PPCRecompilerX64Gen_emitReturnToRDX(x64GenContext_t* x64GenContext)
{
	// PUSH [R15+RDX*(8/4)+offset]
	x64Gen_writeU8(x64GenContext, 0x41);
	x64Gen_writeU8(x64GenContext, 0xFF);
	x64Gen_writeU8(x64GenContext, 0xB4);
	x64Gen_writeU8(x64GenContext, 0x57);
	x64Gen_writeU32(x64GenContext, (uint32)offsetof(PPCRecompilerInstanceData_t, ppcRecompilerDirectJumpTable));
	x64Gen_ret(x64GenContext);
}

bool PPCRecompilerX64Gen_imlInstruction_macro(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext, x64GenContext_t* x64GenContext, IMLInstruction* imlInstruction)
{
	if (imlInstruction->operation == IMLOperation::MACRO_B_TO_REG)
	{
		//x64Gen_int3(x64GenContext);
		uint32 branchDstReg = _reg32(imlInstruction->op_macro.paramReg);
		if(X86_REG_RDX != branchDstReg)
			x64Gen_mov_reg64_reg64(x64GenContext, X86_REG_RDX, branchDstReg);
		if (imlInstruction->op_macro.param != 0)
		{
			// a loop can have this jump as its only way back, so the time slice has to be able to end here too
			x64Gen_bt_mem8(x64GenContext, REG_RESV_HCPU, HCPU_OFFSET(remainingCycles), 31); // check if negative
			const sint32 jumpIfCyclesLeft = x64GenContext->emitter->GetWriteIndex();
			x64Gen_jmpc_near(x64GenContext, X86_CONDITION_NOT_CARRY, 0);
			// JMP [R15+offset], entry 0: leave the recompiler, RDX is the instruction pointer
			x64Gen_writeU8(x64GenContext, 0x41);
			x64Gen_writeU8(x64GenContext, 0xFF);
			x64Gen_writeU8(x64GenContext, 0xA7);
			x64Gen_writeU32(x64GenContext, (uint32)offsetof(PPCRecompilerInstanceData_t, ppcRecompilerDirectJumpTable));
			PPCRecompilerX64Gen_redirectRelativeJump(x64GenContext, jumpIfCyclesLeft, x64GenContext->emitter->GetWriteIndex());
		}
		// potential optimization: Use branchDstReg directly if possible instead of moving to RDX/EDX
		const BranchToRegKind kind = (BranchToRegKind)imlInstruction->op_macro.paramU16;
		if (kind == BranchToRegKind::RETURN)
			PPCRecompilerX64Gen_emitReturnToRDX(x64GenContext);
		else if (kind == BranchToRegKind::CALL)
			PPCRecompilerX64Gen_emitCall(x64GenContext, PPCRecompilerX64Gen_emitJumpToRDX);
		else
			PPCRecompilerX64Gen_emitJumpToRDX(x64GenContext);
		return true;
	}
	else if( imlInstruction->operation == IMLOperation::MACRO_BL )
	{
		const uint32 newLR = imlInstruction->op_macro.param + 4;
		const uint32 newIP = imlInstruction->op_macro.param2;
		PPCRecompilerX64Gen_emitCall(x64GenContext, [newLR, newIP](x64GenContext_t* x64GenContext) {
			// MOV DWORD [SPR_LinkRegister], newLR
			x64Gen_mov_mem32Reg64_imm32(x64GenContext, REG_RESV_HCPU, HCPU_OFFSET(spr.LR), newLR);
			// remember new instruction pointer in RDX
			x64Gen_mov_reg64Low32_imm32(x64GenContext, X86_REG_RDX, newIP);
			// since RDX is constant we can use JMP [R15+const_offset] if jumpTableOffset+RDX*2 does not exceed the 2GB boundary
			const uint64 lookupOffset = (uint64)offsetof(PPCRecompilerInstanceData_t, ppcRecompilerDirectJumpTable) + (uint64)newIP * 2ULL;
			if (lookupOffset >= 0x80000000ULL)
			{
				PPCRecompilerX64Gen_emitJumpToRDX(x64GenContext);
			}
			else
			{
				x64Gen_writeU8(x64GenContext, 0x41);
				x64Gen_writeU8(x64GenContext, 0xFF);
				x64Gen_writeU8(x64GenContext, 0xA7);
				x64Gen_writeU32(x64GenContext, (uint32)lookupOffset);
			}
		});
		return true;
	}
	else if( imlInstruction->operation == IMLOperation::MACRO_B_FAR )
	{
		// remember new instruction pointer in RDX
		uint32 newIP = imlInstruction->op_macro.param2;
		x64Gen_mov_reg64Low32_imm32(x64GenContext, X86_REG_RDX, newIP);
		// Since RDX is constant we can use JMP [R15+const_offset] if jumpTableOffset+RDX*2 does not exceed the 2GB boundary
		uint64 lookupOffset = (uint64)offsetof(PPCRecompilerInstanceData_t, ppcRecompilerDirectJumpTable) + (uint64)newIP * 2ULL;
		if (lookupOffset >= 0x80000000ULL)
		{
			// JMP [offset+RDX*(8/4)+R15]
			x64Gen_writeU8(x64GenContext, 0x41);
			x64Gen_writeU8(x64GenContext, 0xFF);
			x64Gen_writeU8(x64GenContext, 0xA4);
			x64Gen_writeU8(x64GenContext, 0x57);
			x64Gen_writeU32(x64GenContext, (uint32)offsetof(PPCRecompilerInstanceData_t, ppcRecompilerDirectJumpTable));
		}
		else
		{
			x64Gen_writeU8(x64GenContext, 0x41);
			x64Gen_writeU8(x64GenContext, 0xFF);
			x64Gen_writeU8(x64GenContext, 0xA7);
			x64Gen_writeU32(x64GenContext, (uint32)lookupOffset);
		}
		return true;
	}
	else if( imlInstruction->operation == IMLOperation::MACRO_LEAVE )
	{
		uint32 currentInstructionAddress = imlInstruction->op_macro.param;
		// remember PC value in REG_EDX
		x64Gen_mov_reg64Low32_imm32(x64GenContext, X86_REG_RDX, currentInstructionAddress);

		uint32 newIP = 0; // special value for recompiler exit
		uint64 lookupOffset = (uint64)&(((PPCRecompilerInstanceData_t*)NULL)->ppcRecompilerDirectJumpTable) + (uint64)newIP * 2ULL;
		// JMP [R15+offset]
		x64Gen_writeU8(x64GenContext, 0x41);
		x64Gen_writeU8(x64GenContext, 0xFF);
		x64Gen_writeU8(x64GenContext, 0xA7);
		x64Gen_writeU32(x64GenContext, (uint32)lookupOffset);
		return true;
	}
	else if( imlInstruction->operation == IMLOperation::MACRO_DEBUGBREAK )
	{
		x64Gen_mov_reg64Low32_imm32(x64GenContext, REG_RESV_TEMP, imlInstruction->op_macro.param2);
		x64Gen_int3(x64GenContext);
		return true;
	}
	else if( imlInstruction->operation == IMLOperation::MACRO_COUNT_CYCLES )
	{
		uint32 cycleCount = imlInstruction->op_macro.param;
		x64Gen_sub_mem32reg64_imm32(x64GenContext, REG_RESV_HCPU, HCPU_OFFSET(remainingCycles), cycleCount);
		return true;
	}
	else if( imlInstruction->operation == IMLOperation::MACRO_HLE )
	{
		uint32 ppcAddress = imlInstruction->op_macro.param;
		uint32 funcId = imlInstruction->op_macro.param2;
		// update instruction pointer
		x64Gen_mov_mem32Reg64_imm32(x64GenContext, REG_RESV_HCPU, HCPU_OFFSET(instructionPointer), ppcAddress);
		// set parameters
		x64Gen_mov_reg64_reg64(x64GenContext, X86_REG_RCX, REG_RESV_HCPU);
		x64Gen_sub_reg64_imm32(x64GenContext, X86_REG_RCX, HCPU_BIAS);
		x64Gen_mov_reg64_imm64(x64GenContext, X86_REG_RDX, funcId);
		// restore stackpointer from hCPU->rspTemp
		x64Emit_mov_reg64_mem64(x64GenContext, X86_REG_RSP, REG_RESV_HCPU, HCPU_OFFSET(rspTemp));
		// reserve space on stack for call parameters
		x64Gen_sub_reg64_imm32(x64GenContext, X86_REG_RSP, 8*11); // must be uneven number in order to retain stack 0x10 alignment
		x64Gen_mov_reg64_imm64(x64GenContext, X86_REG_RBP, 0);
		// call HLE function
		x64Gen_mov_reg64_imm64(x64GenContext, X86_REG_RAX, PPCREC_HOST_CALL_TARGET(PPCRecompiler_virtualHLE)); // PS5: through a thunk
		x64Gen_call_reg64(x64GenContext, X86_REG_RAX);
		// restore RSP to hCPU (from RAX, result of PPCRecompiler_virtualHLE)
		x64Gen_mov_reg64_reg64(x64GenContext, REG_RESV_HCPU, X86_REG_RAX);
		x64Gen_add_reg64_imm32(x64GenContext, REG_RESV_HCPU, HCPU_BIAS);
		// MOV R15, ppcRecompilerInstanceData
		x64Gen_mov_reg64_imm64(x64GenContext, REG_RESV_RECDATA, (uint64)ppcRecompilerInstanceData);
		// MOV R13, memory_base
		x64Gen_mov_reg64_imm64(x64GenContext, REG_RESV_MEMBASE, (uint64)memory_base);
		// check if cycles where decreased beyond zero, if yes -> leave recompiler
		x64Gen_bt_mem8(x64GenContext, REG_RESV_HCPU, HCPU_OFFSET(remainingCycles), 31); // check if negative
		sint32 jumpInstructionOffset1 = x64GenContext->emitter->GetWriteIndex();
		x64Gen_jmpc_near(x64GenContext, X86_CONDITION_NOT_CARRY, 0);

		x64Emit_mov_reg64_mem32(x64GenContext, X86_REG_RDX, REG_RESV_HCPU, HCPU_OFFSET(instructionPointer));
		// set EAX to 0 (we assume that ppcRecompilerDirectJumpTable[0] will be a recompiler escape function)
		x64Gen_xor_reg32_reg32(x64GenContext, X86_REG_RAX, X86_REG_RAX);
		// ADD RAX, REG_RESV_RECDATA
		x64Gen_add_reg64_reg64(x64GenContext, X86_REG_RAX, REG_RESV_RECDATA);
		// JMP [recompilerCallTable+EAX/4*8]
		x64Gen_jmp_memReg64(x64GenContext, X86_REG_RAX, (uint32)offsetof(PPCRecompilerInstanceData_t, ppcRecompilerDirectJumpTable));
		PPCRecompilerX64Gen_redirectRelativeJump(x64GenContext, jumpInstructionOffset1, x64GenContext->emitter->GetWriteIndex());
		// go on at the instruction pointer. The code that called this library function goes on behind its call
		x64Emit_mov_reg64_mem32(x64GenContext, X86_REG_RDX, REG_RESV_HCPU, HCPU_OFFSET(instructionPointer));
		PPCRecompilerX64Gen_emitReturnToRDX(x64GenContext);
		return true;
	}
	else
	{
		debug_printf("Unknown recompiler macro operation %d\n", static_cast<sint32>(imlInstruction->operation));
		assert_dbg();
	}
	return false;
}

/*
* Load from memory
*/
bool PPCRecompilerX64Gen_imlInstruction_load(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext, x64GenContext_t* x64GenContext, IMLInstruction* imlInstruction, bool indexed)
{
	cemu_assert_debug(imlInstruction->op_storeLoad.registerData.GetRegFormat() == IMLRegFormat::I32);
	cemu_assert_debug(imlInstruction->op_storeLoad.registerMem.GetRegFormat() == IMLRegFormat::I32);
	if (indexed)
		cemu_assert_debug(imlInstruction->op_storeLoad.registerMem2.GetRegFormat() == IMLRegFormat::I32);

	IMLRegID realRegisterData = imlInstruction->op_storeLoad.registerData.GetRegID();
	IMLRegID realRegisterMem = imlInstruction->op_storeLoad.registerMem.GetRegID();
	IMLRegID realRegisterMem2 = PPC_REC_INVALID_REGISTER;
	if( indexed )
		realRegisterMem2 = imlInstruction->op_storeLoad.registerMem2.GetRegID();
	if( indexed && realRegisterMem == realRegisterMem2 )
	{
		return false;
	}
	if( indexed && realRegisterData == realRegisterMem2 )
	{
		// for indexed memory access realRegisterData must not be the same register as the second memory register,
		// this can easily be worked around by swapping realRegisterMem and realRegisterMem2
		std::swap(realRegisterMem, realRegisterMem2);
	}

	bool signExtend = imlInstruction->op_storeLoad.flags2.signExtend;
	bool switchEndian = imlInstruction->op_storeLoad.flags2.swapEndian;
	if( imlInstruction->op_storeLoad.copyWidth == 32 )
	{
		if (indexed)
		{
			x64Gen_lea_reg64Low32_reg64Low32PlusReg64Low32(x64GenContext, REG_RESV_TEMP, realRegisterMem, realRegisterMem2);
		}
		if( g_CPUFeatures.x86.movbe && switchEndian )
		{
			if (indexed)
			{
				x64Gen_movBEZeroExtend_reg64_mem32Reg64PlusReg64(x64GenContext, realRegisterData, REG_RESV_MEMBASE, REG_RESV_TEMP, imlInstruction->op_storeLoad.immS32);
			}
			else
			{
				x64Gen_movBEZeroExtend_reg64_mem32Reg64PlusReg64(x64GenContext, realRegisterData, REG_RESV_MEMBASE, realRegisterMem, imlInstruction->op_storeLoad.immS32);
			}
		}
		else
		{
			if (indexed)
			{
				x64Emit_mov_reg32_mem32(x64GenContext, realRegisterData, REG_RESV_MEMBASE, REG_RESV_TEMP, imlInstruction->op_storeLoad.immS32);
				if (switchEndian)
					x64Gen_bswap_reg64Lower32bit(x64GenContext, realRegisterData);
			}
			else
			{
				x64Emit_mov_reg32_mem32(x64GenContext, realRegisterData, REG_RESV_MEMBASE, realRegisterMem, imlInstruction->op_storeLoad.immS32);
				if (switchEndian)
					x64Gen_bswap_reg64Lower32bit(x64GenContext, realRegisterData);
			}
		}
	}
	else if( imlInstruction->op_storeLoad.copyWidth == 16 )
	{
		if (indexed)
		{
			x64Gen_add_reg64Low32_reg64Low32(x64GenContext, realRegisterMem, realRegisterMem2);
		}			
		if(g_CPUFeatures.x86.movbe && switchEndian )
		{
			x64Gen_movBEZeroExtend_reg64Low16_mem16Reg64PlusReg64(x64GenContext, realRegisterData, REG_RESV_MEMBASE, realRegisterMem, imlInstruction->op_storeLoad.immS32);
			if( indexed && realRegisterMem != realRegisterData )
				x64Gen_sub_reg64Low32_reg64Low32(x64GenContext, realRegisterMem, realRegisterMem2);
		}
		else
		{
			x64Gen_movZeroExtend_reg64Low16_mem16Reg64PlusReg64(x64GenContext, realRegisterData, REG_RESV_MEMBASE, realRegisterMem, imlInstruction->op_storeLoad.immS32);
			if( indexed && realRegisterMem != realRegisterData )
				x64Gen_sub_reg64Low32_reg64Low32(x64GenContext, realRegisterMem, realRegisterMem2);
			if( switchEndian )
				x64Gen_rol_reg64Low16_imm8(x64GenContext, realRegisterData, 8);
		}
		if( signExtend )
			x64Gen_movSignExtend_reg64Low32_reg64Low16(x64GenContext, realRegisterData, realRegisterData);
		else
			x64Gen_movZeroExtend_reg64Low32_reg64Low16(x64GenContext, realRegisterData, realRegisterData);
	}
	else if( imlInstruction->op_storeLoad.copyWidth == 8 )
	{
		if( indexed )
			x64Gen_add_reg64Low32_reg64Low32(x64GenContext, realRegisterMem, realRegisterMem2);
		if( signExtend )
			x64Gen_movSignExtend_reg64Low32_mem8Reg64PlusReg64(x64GenContext, realRegisterData, REG_RESV_MEMBASE, realRegisterMem, imlInstruction->op_storeLoad.immS32);
		else
			x64Emit_movZX_reg32_mem8(x64GenContext, realRegisterData, REG_RESV_MEMBASE, realRegisterMem, imlInstruction->op_storeLoad.immS32);
		if( indexed && realRegisterMem != realRegisterData )
			x64Gen_sub_reg64Low32_reg64Low32(x64GenContext, realRegisterMem, realRegisterMem2);
	}
	else
		return false;
	return true;
}

/*
* Write to memory
*/
bool PPCRecompilerX64Gen_imlInstruction_store(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext, x64GenContext_t* x64GenContext, IMLInstruction* imlInstruction, bool indexed)
{
	cemu_assert_debug(imlInstruction->op_storeLoad.registerData.GetRegFormat() == IMLRegFormat::I32);
	cemu_assert_debug(imlInstruction->op_storeLoad.registerMem.GetRegFormat() == IMLRegFormat::I32);
	if (indexed)
		cemu_assert_debug(imlInstruction->op_storeLoad.registerMem2.GetRegFormat() == IMLRegFormat::I32);

	IMLRegID realRegisterData = imlInstruction->op_storeLoad.registerData.GetRegID();
	IMLRegID realRegisterMem = imlInstruction->op_storeLoad.registerMem.GetRegID();
	IMLRegID realRegisterMem2 = PPC_REC_INVALID_REGISTER;
	if (indexed)
		realRegisterMem2 = imlInstruction->op_storeLoad.registerMem2.GetRegID();

	if (indexed && realRegisterMem == realRegisterMem2)
	{
		return false;
	}
	if (indexed && realRegisterData == realRegisterMem2)
	{
		// for indexed memory access realRegisterData must not be the same register as the second memory register,
		// this can easily be worked around by swapping realRegisterMem and realRegisterMem2
		std::swap(realRegisterMem, realRegisterMem2);
	}

	bool signExtend = imlInstruction->op_storeLoad.flags2.signExtend;
	bool swapEndian = imlInstruction->op_storeLoad.flags2.swapEndian;
	if (imlInstruction->op_storeLoad.copyWidth == 32)
	{
		uint32 valueRegister;
		if ((swapEndian == false || g_CPUFeatures.x86.movbe) && realRegisterMem != realRegisterData)
		{
			valueRegister = realRegisterData;
		}
		else
		{
			x64Gen_mov_reg64_reg64(x64GenContext, REG_RESV_TEMP, realRegisterData);
			valueRegister = REG_RESV_TEMP;
		}
		if (!g_CPUFeatures.x86.movbe && swapEndian)
			x64Gen_bswap_reg64Lower32bit(x64GenContext, valueRegister);
		if (indexed)
			x64Gen_add_reg64Low32_reg64Low32(x64GenContext, realRegisterMem, realRegisterMem2);
		if (g_CPUFeatures.x86.movbe && swapEndian)
			x64Gen_movBETruncate_mem32Reg64PlusReg64_reg64(x64GenContext, REG_RESV_MEMBASE, realRegisterMem, imlInstruction->op_storeLoad.immS32, valueRegister);
		else
			x64Gen_movTruncate_mem32Reg64PlusReg64_reg64(x64GenContext, REG_RESV_MEMBASE, realRegisterMem, imlInstruction->op_storeLoad.immS32, valueRegister);
		if (indexed)
			x64Gen_sub_reg64Low32_reg64Low32(x64GenContext, realRegisterMem, realRegisterMem2);
	}
	else if (imlInstruction->op_storeLoad.copyWidth == 16)
	{
		x64Gen_mov_reg64_reg64(x64GenContext, REG_RESV_TEMP, realRegisterData);
		if (swapEndian)
			x64Gen_rol_reg64Low16_imm8(x64GenContext, REG_RESV_TEMP, 8);
		if (indexed)
			x64Gen_add_reg64Low32_reg64Low32(x64GenContext, realRegisterMem, realRegisterMem2);
		x64Gen_movTruncate_mem16Reg64PlusReg64_reg64(x64GenContext, REG_RESV_MEMBASE, realRegisterMem, imlInstruction->op_storeLoad.immS32, REG_RESV_TEMP);
		if (indexed)
			x64Gen_sub_reg64Low32_reg64Low32(x64GenContext, realRegisterMem, realRegisterMem2);
		// todo: Optimize this, e.g. by using MOVBE
	}
	else if (imlInstruction->op_storeLoad.copyWidth == 8)
	{
		if (indexed && realRegisterMem == realRegisterData)
		{
			x64Gen_mov_reg64_reg64(x64GenContext, REG_RESV_TEMP, realRegisterData);
			realRegisterData = REG_RESV_TEMP;
		}
		if (indexed)
			x64Gen_add_reg64Low32_reg64Low32(x64GenContext, realRegisterMem, realRegisterMem2);
		x64Gen_movTruncate_mem8Reg64PlusReg64_reg64(x64GenContext, REG_RESV_MEMBASE, realRegisterMem, imlInstruction->op_storeLoad.immS32, realRegisterData);
		if (indexed)
			x64Gen_sub_reg64Low32_reg64Low32(x64GenContext, realRegisterMem, realRegisterMem2);
	}
	else
		return false;
	return true;
}

void PPCRecompilerX64Gen_imlInstruction_atomic_cmp_store(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext, x64GenContext_t* x64GenContext, IMLInstruction* imlInstruction)
{
	auto regBoolOut = _reg32_from_reg8(_reg8(imlInstruction->op_atomic_compare_store.regBoolOut));
	auto regEA = _reg32(imlInstruction->op_atomic_compare_store.regEA);
	auto regVal = _reg32(imlInstruction->op_atomic_compare_store.regWriteValue);
	auto regCmp = _reg32(imlInstruction->op_atomic_compare_store.regCompareValue);

	cemu_assert_debug(regBoolOut == X86_REG_EAX);
	cemu_assert_debug(regEA != X86_REG_EAX);
	cemu_assert_debug(regVal != X86_REG_EAX);
	cemu_assert_debug(regCmp != X86_REG_EAX);

	x64GenContext->emitter->MOV_dd(X86_REG_EAX, regCmp);
	x64GenContext->emitter->LockPrefix();
	x64GenContext->emitter->CMPXCHG_dd_l(REG_RESV_MEMBASE, 0, _reg64_from_reg32(regEA), 1, regVal);
	x64GenContext->emitter->SETcc_b(X86Cond::X86_CONDITION_Z, regBoolOut);
	x64GenContext->emitter->AND_di32(regBoolOut, 1); // SETcc doesn't clear the upper bits so we do it manually here
}

void PPCRecompilerX64Gen_imlInstruction_call_imm(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext, x64GenContext_t* x64GenContext, IMLInstruction* imlInstruction)
{
	// the register allocator takes care of spilling volatile registers and moving parameters to the right registers, so we don't need to do any special handling here
	x64Gen_sub_reg64_imm32(x64GenContext, X86_REG_RSP, HCPU_BIAS + 0x20); // below PPCInterpreter_t, reserve enough space for any parameters while keeping stack alignment of 16 intact
	x64GenContext->emitter->MOV_qi64(X86_REG_RAX, PPCREC_HOST_CALL_TARGET(imlInstruction->op_call_imm.callAddress)); // PS5: through a thunk
	x64GenContext->emitter->CALL_q(X86_REG_RAX);
	x64Gen_add_reg64_imm32(x64GenContext, X86_REG_RSP, HCPU_BIAS + 0x20);
	// a note about the stack pointer:
	// currently the code generated by generateEnterRecompilerCode makes sure the stack is 16 byte aligned, so we don't need to fix it up here
}

bool PPCRecompilerX64Gen_imlInstruction_r_r(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext, x64GenContext_t* x64GenContext, IMLInstruction* imlInstruction)
{
	auto regR = _reg32(imlInstruction->op_r_r.regR);
	auto regA = _reg32(imlInstruction->op_r_r.regA);

	if (imlInstruction->operation == IMLOperation::OP_ASSIGN)
	{
		// registerResult = registerA
		if (regR != regA)
			x64Gen_mov_reg64Low32_reg64Low32(x64GenContext, regR, regA);
	}
	else if (imlInstruction->operation == IMLOperation::OP_ENDIAN_SWAP)
	{
		if (regA != regR)
			x64Gen_mov_reg64Low32_reg64Low32(x64GenContext, regR, regA); // if movbe is available we can move and swap in a single instruction?
		x64Gen_bswap_reg64Lower32bit(x64GenContext, regR);
	}
	else if( imlInstruction->operation == IMLOperation::OP_ASSIGN_S8_TO_S32 )
	{
		x64Gen_movSignExtend_reg64Low32_reg64Low8(x64GenContext, regR, regA);
	}
	else if (imlInstruction->operation == IMLOperation::OP_ASSIGN_S16_TO_S32)
	{
		x64Gen_movSignExtend_reg64Low32_reg64Low16(x64GenContext, regR, reg32ToReg16(regA));
	}
	else if( imlInstruction->operation == IMLOperation::OP_NOT )
	{
		// copy register content if different registers
		if( regR != regA )
			x64Gen_mov_reg64_reg64(x64GenContext, regR, regA);
		x64Gen_not_reg64Low32(x64GenContext, regR);
	}
	else if (imlInstruction->operation == IMLOperation::OP_NEG)
	{
		// copy register content if different registers
		if (regR != regA)
			x64Gen_mov_reg64_reg64(x64GenContext, regR, regA);
		x64Gen_neg_reg64Low32(x64GenContext, regR);
	}
	else if( imlInstruction->operation == IMLOperation::OP_CNTLZW )
	{
		// count leading zeros
		// LZCNT instruction (part of SSE4, CPUID.80000001H:ECX.ABM[Bit 5])
		if(g_CPUFeatures.x86.lzcnt)
		{
			x64Gen_lzcnt_reg64Low32_reg64Low32(x64GenContext, regR, regA);
		}
		else
		{
			x64Gen_test_reg64Low32_reg64Low32(x64GenContext, regA, regA);
			sint32 jumpInstructionOffset1 = x64GenContext->emitter->GetWriteIndex();
			x64Gen_jmpc_near(x64GenContext, X86_CONDITION_EQUAL, 0);
			x64Gen_bsr_reg64Low32_reg64Low32(x64GenContext, regR, regA);
			x64Gen_neg_reg64Low32(x64GenContext, regR);
			x64Gen_add_reg64Low32_imm32(x64GenContext, regR, 32-1);
			sint32 jumpInstructionOffset2 = x64GenContext->emitter->GetWriteIndex();
			x64Gen_jmpc_near(x64GenContext, X86_CONDITION_NONE, 0);
			PPCRecompilerX64Gen_redirectRelativeJump(x64GenContext, jumpInstructionOffset1, x64GenContext->emitter->GetWriteIndex());
			x64Gen_mov_reg64Low32_imm32(x64GenContext, regR, 32);
			PPCRecompilerX64Gen_redirectRelativeJump(x64GenContext, jumpInstructionOffset2, x64GenContext->emitter->GetWriteIndex());
		}
	}
	else if( imlInstruction->operation == IMLOperation::OP_X86_CMP)
	{
		x64GenContext->emitter->CMP_dd(regR, regA);
	}
	else
	{
		cemuLog_logDebug(LogType::Force, "PPCRecompilerX64Gen_imlInstruction_r_r(): Unsupported operation 0x%x\n", static_cast<uint32>(imlInstruction->operation));
		return false;
	}
	return true;
}

bool PPCRecompilerX64Gen_imlInstruction_r_s32(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext, x64GenContext_t* x64GenContext, IMLInstruction* imlInstruction)
{
	auto regR = _reg32(imlInstruction->op_r_immS32.regR);

	if( imlInstruction->operation == IMLOperation::OP_ASSIGN )
	{
		x64Gen_mov_reg64Low32_imm32(x64GenContext, regR, (uint32)imlInstruction->op_r_immS32.immS32);
	}
	else if( imlInstruction->operation == IMLOperation::OP_LEFT_ROTATE )
	{
		cemu_assert_debug((imlInstruction->op_r_immS32.immS32 & 0x80) == 0);
		x64Gen_rol_reg64Low32_imm8(x64GenContext, regR, (uint8)imlInstruction->op_r_immS32.immS32);
	}
	else if( imlInstruction->operation == IMLOperation::OP_X86_CMP)
	{
		sint32 imm = imlInstruction->op_r_immS32.immS32;
		x64GenContext->emitter->CMP_di32(regR, imm);
	}
	else
	{
		cemuLog_logDebug(LogType::Force, "PPCRecompilerX64Gen_imlInstruction_r_s32(): Unsupported operation 0x%x\n", static_cast<uint32>(imlInstruction->operation));
		return false;
	}
	return true;
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: LEA regR, [regA + imm]
static void PPCRecompilerX64Gen_ps5Lea(x64GenContext_t* x64GenContext, uint32 regR, uint32 regA, sint32 imm)
{
	const bool isShort = imm == (sint8)imm;
	if (regR >= 8 || regA >= 8)
		x64Gen_writeU8(x64GenContext, 0x40 | (regR >= 8 ? 4 : 0) | (regA >= 8 ? 1 : 0));
	x64Gen_writeU8(x64GenContext, 0x8D);
	x64Gen_writeU8(x64GenContext, (isShort ? 0x40 : 0x80) | (regR & 7) << 3 | (regA & 7));
	if ((regA & 7) == 4)
		x64Gen_writeU8(x64GenContext, 0x24); // RSP and R12 as a base need a SIB byte
	if (isShort)
		x64Gen_writeU8(x64GenContext, (uint8)imm);
	else
		x64Gen_writeU32(x64GenContext, (uint32)imm);
}

// PS5: LEA regR, [regA + regB]
static void PPCRecompilerX64Gen_ps5Lea2(x64GenContext_t* x64GenContext, uint32 regR, uint32 regA, uint32 regB)
{
	if ((regA & 7) == 5)
		std::swap(regA, regB); // RBP and R13 as a base need an offset
	const bool needsOffset = (regA & 7) == 5;
	cemu_assert_debug(regB != X86_REG_RSP);
	if (regR >= 8 || regA >= 8 || regB >= 8)
		x64Gen_writeU8(x64GenContext, 0x40 | (regR >= 8 ? 4 : 0) | (regB >= 8 ? 2 : 0) | (regA >= 8 ? 1 : 0));
	x64Gen_writeU8(x64GenContext, 0x8D);
	x64Gen_writeU8(x64GenContext, (needsOffset ? 0x44 : 0x04) | (regR & 7) << 3);
	x64Gen_writeU8(x64GenContext, (regB & 7) << 3 | (regA & 7));
	if (needsOffset)
		x64Gen_writeU8(x64GenContext, 0);
}
#endif

bool PPCRecompilerX64Gen_imlInstruction_r_r_r(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext, x64GenContext_t* x64GenContext, IMLInstruction* imlInstruction)
{
	auto rRegResult = _reg32(imlInstruction->op_r_r_r.regR);
	auto rRegOperand1 = _reg32(imlInstruction->op_r_r_r.regA);
	auto rRegOperand2 = _reg32(imlInstruction->op_r_r_r.regB);

	if (imlInstruction->operation == IMLOperation::OP_ADD)
	{
		// registerResult = registerOperand1 + registerOperand2
		if( (rRegResult == rRegOperand1) || (rRegResult == rRegOperand2) )
		{
			// be careful not to overwrite the operand before we use it
			if( rRegResult == rRegOperand1 )
				x64Gen_add_reg64Low32_reg64Low32(x64GenContext, rRegResult, rRegOperand2);
			else
				x64Gen_add_reg64Low32_reg64Low32(x64GenContext, rRegResult, rRegOperand1);
		}
		else
		{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			PPCRecompilerX64Gen_ps5Lea2(x64GenContext, rRegResult, rRegOperand1, rRegOperand2);
#else
			// copy operand1 to destination register before doing addition
			x64Gen_mov_reg64_reg64(x64GenContext, rRegResult, rRegOperand1);
			x64Gen_add_reg64Low32_reg64Low32(x64GenContext, rRegResult, rRegOperand2);
#endif
		}
	}
	else if( imlInstruction->operation == IMLOperation::OP_SUB )
	{
		if( rRegOperand1 == rRegOperand2 )
		{
			// result = operand1 - operand1 -> 0
			x64Gen_sub_reg64Low32_reg64Low32(x64GenContext, rRegResult, rRegResult);
		}
		else if( rRegResult == rRegOperand1 )
		{
			// result = result - operand2
			x64Gen_sub_reg64Low32_reg64Low32(x64GenContext, rRegResult, rRegOperand2);
		}
		else if ( rRegResult == rRegOperand2 )
		{
			// result = operand1 - result
			x64Gen_neg_reg64Low32(x64GenContext, rRegResult);
			x64Gen_add_reg64Low32_reg64Low32(x64GenContext, rRegResult, rRegOperand1);
		}
		else
		{
			x64Gen_mov_reg64_reg64(x64GenContext, rRegResult, rRegOperand1);
			x64Gen_sub_reg64Low32_reg64Low32(x64GenContext, rRegResult, rRegOperand2);
		}
	}
	else if (imlInstruction->operation == IMLOperation::OP_OR || imlInstruction->operation == IMLOperation::OP_AND || imlInstruction->operation == IMLOperation::OP_XOR)
	{
		if (rRegResult == rRegOperand2)
			std::swap(rRegOperand1, rRegOperand2);

		if (rRegResult != rRegOperand1)
			x64Gen_mov_reg64_reg64(x64GenContext, rRegResult, rRegOperand1);

		if (imlInstruction->operation == IMLOperation::OP_OR)
			x64Gen_or_reg64Low32_reg64Low32(x64GenContext, rRegResult, rRegOperand2);
		else if (imlInstruction->operation == IMLOperation::OP_AND)
			x64Gen_and_reg64Low32_reg64Low32(x64GenContext, rRegResult, rRegOperand2);
		else
			x64Gen_xor_reg64Low32_reg64Low32(x64GenContext, rRegResult, rRegOperand2);
	}
	else if( imlInstruction->operation == IMLOperation::OP_MULTIPLY_SIGNED )
	{
		// registerResult = registerOperand1 * registerOperand2
		if( (rRegResult == rRegOperand1) || (rRegResult == rRegOperand2) )
		{
			// be careful not to overwrite the operand before we use it
			if( rRegResult == rRegOperand1 )
				x64Gen_imul_reg64Low32_reg64Low32(x64GenContext, rRegResult, rRegOperand2);
			else
				x64Gen_imul_reg64Low32_reg64Low32(x64GenContext, rRegResult, rRegOperand1);
		}
		else
		{
			// copy operand1 to destination register before doing multiplication
			x64Gen_mov_reg64_reg64(x64GenContext, rRegResult, rRegOperand1);
			// add operand2
			x64Gen_imul_reg64Low32_reg64Low32(x64GenContext, rRegResult, rRegOperand2);
		}
	}
	else if( imlInstruction->operation == IMLOperation::OP_SLW || imlInstruction->operation == IMLOperation::OP_SRW )
	{
		// registerResult = registerOperand1(rA) >> registerOperand2(rB) (up to 63 bits)

		if (g_CPUFeatures.x86.bmi2 && imlInstruction->operation == IMLOperation::OP_SRW)
		{
			// use BMI2 SHRX if available
			x64Gen_shrx_reg64_reg64_reg64(x64GenContext, rRegResult, rRegOperand1, rRegOperand2);
		}
		else if (g_CPUFeatures.x86.bmi2 && imlInstruction->operation == IMLOperation::OP_SLW)
		{
			// use BMI2 SHLX if available
			x64Gen_shlx_reg64_reg64_reg64(x64GenContext, rRegResult, rRegOperand1, rRegOperand2);
			x64Gen_and_reg64Low32_reg64Low32(x64GenContext, rRegResult, rRegResult); // trim result to 32bit
		}
		else
		{
			// lazy and slow way to do shift by register without relying on ECX/CL or BMI2
			x64Gen_mov_reg64_reg64(x64GenContext, REG_RESV_TEMP, rRegOperand1);
			for (sint32 b = 0; b < 6; b++)
			{
				x64Gen_test_reg64Low32_imm32(x64GenContext, rRegOperand2, (1 << b));
				sint32 jumpInstructionOffset = x64GenContext->emitter->GetWriteIndex();
				x64Gen_jmpc_near(x64GenContext, X86_CONDITION_EQUAL, 0); // jump if bit not set
				if (b == 5)
				{
					x64Gen_xor_reg64Low32_reg64Low32(x64GenContext, REG_RESV_TEMP, REG_RESV_TEMP);
				}
				else
				{
					if (imlInstruction->operation == IMLOperation::OP_SLW)
						x64Gen_shl_reg64Low32_imm8(x64GenContext, REG_RESV_TEMP, (1 << b));
					else
						x64Gen_shr_reg64Low32_imm8(x64GenContext, REG_RESV_TEMP, (1 << b));
				}
				PPCRecompilerX64Gen_redirectRelativeJump(x64GenContext, jumpInstructionOffset, x64GenContext->emitter->GetWriteIndex());
			}
			x64Gen_mov_reg64_reg64(x64GenContext, rRegResult, REG_RESV_TEMP);
		}
	}
	else if( imlInstruction->operation == IMLOperation::OP_LEFT_ROTATE )
	{
		// todo: Use BMI2 rotate if available
		// check if CL/ECX/RCX is available
		if( rRegResult != X86_REG_RCX && rRegOperand1 != X86_REG_RCX && rRegOperand2 != X86_REG_RCX )
		{
			// move operand 1 to temp register
			x64Gen_mov_reg64_reg64(x64GenContext, REG_RESV_TEMP, rRegOperand1);
			// swap operand 2 with RCX
			x64Gen_xchg_reg64_reg64(x64GenContext, X86_REG_RCX, rRegOperand2);
			// rotate
			x64Gen_rol_reg64Low32_cl(x64GenContext, REG_RESV_TEMP);
			// undo swap operand 2 with RCX
			x64Gen_xchg_reg64_reg64(x64GenContext, X86_REG_RCX, rRegOperand2);
			// copy to result register
			x64Gen_mov_reg64_reg64(x64GenContext, rRegResult, REG_RESV_TEMP);
		}
		else
		{
			x64Gen_mov_reg64_reg64(x64GenContext, REG_RESV_TEMP, rRegOperand1);
			// lazy and slow way to do shift by register without relying on ECX/CL
			for(sint32 b=0; b<5; b++)
			{
				x64Gen_test_reg64Low32_imm32(x64GenContext, rRegOperand2, (1<<b));
				sint32 jumpInstructionOffset = x64GenContext->emitter->GetWriteIndex();
				x64Gen_jmpc_near(x64GenContext, X86_CONDITION_EQUAL, 0); // jump if bit not set
				x64Gen_rol_reg64Low32_imm8(x64GenContext, REG_RESV_TEMP, (1<<b));
				PPCRecompilerX64Gen_redirectRelativeJump(x64GenContext, jumpInstructionOffset, x64GenContext->emitter->GetWriteIndex());
			}
			x64Gen_mov_reg64_reg64(x64GenContext, rRegResult, REG_RESV_TEMP);
		}
	}
	else if (imlInstruction->operation == IMLOperation::OP_RIGHT_SHIFT_S ||
		imlInstruction->operation == IMLOperation::OP_RIGHT_SHIFT_U ||
		imlInstruction->operation == IMLOperation::OP_LEFT_SHIFT)
	{
		if(g_CPUFeatures.x86.bmi2)
		{
			if (imlInstruction->operation == IMLOperation::OP_RIGHT_SHIFT_S)
				x64Gen_sarx_reg32_reg32_reg32(x64GenContext, rRegResult, rRegOperand1, rRegOperand2);
			else if (imlInstruction->operation == IMLOperation::OP_RIGHT_SHIFT_U)
				x64Gen_shrx_reg32_reg32_reg32(x64GenContext, rRegResult, rRegOperand1, rRegOperand2);
			else if (imlInstruction->operation == IMLOperation::OP_LEFT_SHIFT)
				x64Gen_shlx_reg32_reg32_reg32(x64GenContext, rRegResult, rRegOperand1, rRegOperand2);
		}
		else
		{
			cemu_assert_debug(rRegOperand2 == X86_REG_ECX);
			bool useTempReg = rRegResult == X86_REG_ECX && rRegOperand1 != X86_REG_ECX;
			auto origRegResult = rRegResult;
			if(useTempReg)
			{
				x64GenContext->emitter->MOV_dd(REG_RESV_TEMP, rRegOperand1);
				rRegResult = REG_RESV_TEMP;
			}
			if(rRegOperand1 != rRegResult)
				x64Gen_mov_reg64_reg64(x64GenContext, rRegResult, rRegOperand1);
			if (imlInstruction->operation == IMLOperation::OP_RIGHT_SHIFT_S)
				x64GenContext->emitter->SAR_d_CL(rRegResult);
			else if (imlInstruction->operation == IMLOperation::OP_RIGHT_SHIFT_U)
				x64GenContext->emitter->SHR_d_CL(rRegResult);
			else if (imlInstruction->operation == IMLOperation::OP_LEFT_SHIFT)
				x64GenContext->emitter->SHL_d_CL(rRegResult);
			if(useTempReg)
				x64GenContext->emitter->MOV_dd(origRegResult, REG_RESV_TEMP);
		}
	}
	else if( imlInstruction->operation == IMLOperation::OP_DIVIDE_SIGNED || imlInstruction->operation == IMLOperation::OP_DIVIDE_UNSIGNED )
	{
		x64Emit_mov_mem32_reg32(x64GenContext, REG_RESV_HCPU, HCPU_OFFSET(temporaryGPR[0]), X86_REG_EAX);
		x64Emit_mov_mem32_reg32(x64GenContext, REG_RESV_HCPU, HCPU_OFFSET(temporaryGPR[1]), X86_REG_EDX);
		// mov operand 2 to temp register
		x64Gen_mov_reg64_reg64(x64GenContext, REG_RESV_TEMP, rRegOperand2);
		// mov operand1 to EAX
		x64Gen_mov_reg64Low32_reg64Low32(x64GenContext, X86_REG_EAX, rRegOperand1);
		// sign or zero extend EAX to EDX:EAX based on division sign mode
		if( imlInstruction->operation == IMLOperation::OP_DIVIDE_SIGNED )
			x64Gen_cdq(x64GenContext);
		else
			x64Gen_xor_reg64Low32_reg64Low32(x64GenContext, X86_REG_EDX, X86_REG_EDX);
		// handle PPC division edge cases without raising x86 #DE
		bool isSignedDivide = imlInstruction->operation == IMLOperation::OP_DIVIDE_SIGNED;
		x64Gen_test_reg64Low32_reg64Low32(x64GenContext, REG_RESV_TEMP, REG_RESV_TEMP);
		sint32 jumpDivisorZero = x64GenContext->emitter->GetWriteIndex();
		x64Gen_jmpc_near(x64GenContext, X86_CONDITION_EQUAL, 0);
		sint32 jumpOverflow = 0;
		if( isSignedDivide )
		{
			x64Gen_cmp_reg64Low32_imm32(x64GenContext, REG_RESV_TEMP, -1);
			sint32 jumpNoOverflow = x64GenContext->emitter->GetWriteIndex();
			x64Gen_jmpc_near(x64GenContext, X86_CONDITION_NOT_EQUAL, 0);
			x64Gen_cmp_reg64Low32_imm32(x64GenContext, X86_REG_EAX, (sint32)0x80000000);
			jumpOverflow = x64GenContext->emitter->GetWriteIndex();
			x64Gen_jmpc_near(x64GenContext, X86_CONDITION_EQUAL, 0);
			PPCRecompilerX64Gen_redirectRelativeJump(x64GenContext, jumpNoOverflow, x64GenContext->emitter->GetWriteIndex());
		}
		// divide
		if( isSignedDivide )
			x64Gen_idiv_reg64Low32(x64GenContext, REG_RESV_TEMP);
		else
			x64Gen_div_reg64Low32(x64GenContext, REG_RESV_TEMP);
		sint32 jumpEnd = x64GenContext->emitter->GetWriteIndex();
		x64Gen_jmpc_near(x64GenContext, X86_CONDITION_NONE, 0);
		// divisor is zero: divw yields the dividend sign, divwu yields zero
		PPCRecompilerX64Gen_redirectRelativeJump(x64GenContext, jumpDivisorZero, x64GenContext->emitter->GetWriteIndex());
		if( isSignedDivide )
		{
			x64Gen_sar_reg64Low32_imm8(x64GenContext, X86_REG_EAX, 31);
			sint32 jumpEndFromZero = x64GenContext->emitter->GetWriteIndex();
			x64Gen_jmpc_near(x64GenContext, X86_CONDITION_NONE, 0);
			// signed overflow yields -1 for divw
			PPCRecompilerX64Gen_redirectRelativeJump(x64GenContext, jumpOverflow, x64GenContext->emitter->GetWriteIndex());
			x64Gen_mov_reg64Low32_imm32(x64GenContext, X86_REG_EAX, 0xFFFFFFFF);
			PPCRecompilerX64Gen_redirectRelativeJump(x64GenContext, jumpEndFromZero, x64GenContext->emitter->GetWriteIndex());
		}
		else
		{
			x64Gen_xor_reg64Low32_reg64Low32(x64GenContext, X86_REG_EAX, X86_REG_EAX);
		}
		PPCRecompilerX64Gen_redirectRelativeJump(x64GenContext, jumpEnd, x64GenContext->emitter->GetWriteIndex());
		// result of division is now stored in EAX, move it to result register
		if( rRegResult != X86_REG_EAX )
			x64Gen_mov_reg64_reg64(x64GenContext, rRegResult, X86_REG_EAX);
		// restore EAX / EDX
		if( rRegResult != X86_REG_RAX )
			x64Emit_mov_reg64_mem32(x64GenContext, X86_REG_EAX, REG_RESV_HCPU, HCPU_OFFSET(temporaryGPR[0]));
		if( rRegResult != X86_REG_RDX )
			x64Emit_mov_reg64_mem32(x64GenContext, X86_REG_EDX, REG_RESV_HCPU, HCPU_OFFSET(temporaryGPR[1]));
	}
	else if( imlInstruction->operation == IMLOperation::OP_MULTIPLY_HIGH_SIGNED || imlInstruction->operation == IMLOperation::OP_MULTIPLY_HIGH_UNSIGNED )
	{
		x64Emit_mov_mem32_reg32(x64GenContext, REG_RESV_HCPU, HCPU_OFFSET(temporaryGPR[0]), X86_REG_EAX);
		x64Emit_mov_mem32_reg32(x64GenContext, REG_RESV_HCPU, HCPU_OFFSET(temporaryGPR[1]), X86_REG_EDX);
		// mov operand 2 to temp register
		x64Gen_mov_reg64_reg64(x64GenContext, REG_RESV_TEMP, rRegOperand2);
		// mov operand1 to EAX
		x64Gen_mov_reg64Low32_reg64Low32(x64GenContext, X86_REG_EAX, rRegOperand1);
		if( imlInstruction->operation == IMLOperation::OP_MULTIPLY_HIGH_SIGNED )
		{
			// zero extend EAX to EDX:EAX
			x64Gen_xor_reg64Low32_reg64Low32(x64GenContext, X86_REG_EDX, X86_REG_EDX);
		}
		else
		{
			// sign extend EAX to EDX:EAX
			x64Gen_cdq(x64GenContext);
		}
		// multiply
		if( imlInstruction->operation == IMLOperation::OP_MULTIPLY_HIGH_SIGNED )
			x64Gen_imul_reg64Low32(x64GenContext, REG_RESV_TEMP);
		else
			x64Gen_mul_reg64Low32(x64GenContext, REG_RESV_TEMP);
		// result of multiplication is now stored in EDX:EAX, move it to result register
		if( rRegResult != X86_REG_EDX )
			x64Gen_mov_reg64_reg64(x64GenContext, rRegResult, X86_REG_EDX);
		// restore EAX / EDX
		if( rRegResult != X86_REG_RAX )
			x64Emit_mov_reg64_mem32(x64GenContext, X86_REG_EAX, REG_RESV_HCPU, HCPU_OFFSET(temporaryGPR[0]));
		if( rRegResult != X86_REG_RDX )
			x64Emit_mov_reg64_mem32(x64GenContext, X86_REG_EDX, REG_RESV_HCPU, HCPU_OFFSET(temporaryGPR[1]));
	}
	else
	{
		cemuLog_logDebug(LogType::Force, "PPCRecompilerX64Gen_imlInstruction_r_r_r(): Unsupported operation 0x%x\n", static_cast<uint32>(imlInstruction->operation));
		return false;
	}
	return true;
}

bool PPCRecompilerX64Gen_imlInstruction_r_r_r_carry(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext, x64GenContext_t* x64GenContext, IMLInstruction* imlInstruction)
{
	auto regR = _reg32(imlInstruction->op_r_r_r_carry.regR);
	auto regA = _reg32(imlInstruction->op_r_r_r_carry.regA);
	auto regB = _reg32(imlInstruction->op_r_r_r_carry.regB);
	auto regCarry = _reg32(imlInstruction->op_r_r_r_carry.regCarry);
	bool carryRegIsShared = regCarry == regA || regCarry == regB;
	cemu_assert_debug(regCarry != regR); // two outputs sharing the same register is undefined behavior

	switch (imlInstruction->operation)
	{
	case IMLOperation::OP_ADD:
		if (regB == regR)
			std::swap(regB, regA);
		if (regR != regA)
			x64GenContext->emitter->MOV_dd(regR, regA);
		if(!carryRegIsShared)
			x64GenContext->emitter->XOR_dd(regCarry, regCarry);
		x64GenContext->emitter->ADD_dd(regR, regB);
		x64GenContext->emitter->SETcc_b(X86_CONDITION_B, _reg8_from_reg32(regCarry)); // below condition checks carry flag
		if(carryRegIsShared)
			x64GenContext->emitter->AND_di8(regCarry, 1); // clear upper bits
		break;
	case IMLOperation::OP_ADD_WITH_CARRY:
		// assumes that carry is already correctly initialized as 0 or 1
		if (regB == regR)
			std::swap(regB, regA);
		if (regR != regA)
			x64GenContext->emitter->MOV_dd(regR, regA);
		x64GenContext->emitter->BT_du8(regCarry, 0); // copy carry register to x86 carry flag
		x64GenContext->emitter->ADC_dd(regR, regB);
		x64GenContext->emitter->SETcc_b(X86_CONDITION_B, _reg8_from_reg32(regCarry));
		break;
	default:
		cemu_assert_unimplemented();
		return false;
	}
	return true;
}

bool PPCRecompilerX64Gen_IsSameCompare(IMLInstruction* imlInstructionA, IMLInstruction* imlInstructionB)
{
	if(imlInstructionA->type != imlInstructionB->type)
		return false;
	if(imlInstructionA->type == IMLType::COMPARE)
		return imlInstructionA->op_compare.regA == imlInstructionB->op_compare.regA && imlInstructionA->op_compare.regB == imlInstructionB->op_compare.regB;
	else if(imlInstructionA->type == IMLType::COMPARE_S32)
		return imlInstructionA->op_compare_s32.regA == imlInstructionB->op_compare_s32.regA && imlInstructionA->op_compare_s32.immS32 == imlInstructionB->op_compare_s32.immS32;
	return false;
}

void PPCRecompilerX64Gen_imlInstruction_r_name(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext, x64GenContext_t* x64GenContext, IMLInstruction* imlInstruction);
void PPCRecompilerX64Gen_imlInstruction_name_r(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext, x64GenContext_t* x64GenContext, IMLInstruction* imlInstruction);

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: a PowerPC compare is one IML compare for each bit of its CR field, and the register allocator mostly puts them into
// one register, with that register's store between two of them. None of what is between them changes the flags, so
// the whole row needs one CMP (or UCOMISD), and registers cleared once: SETcc leaves the bytes above as they were.
struct PS5CompareRow
{
	sint32 count = 1; // of instructions, from the first compare to the last
	uint32 results = 0; // a bit for each register that gets a result
	bool overwritesOperand = false; // the first one: it is compiled as before
};

static uint32 PPCRecompilerX64Gen_ps5CompareResult(const IMLInstruction& ins)
{
	return ins.type == IMLType::COMPARE ? ins.op_compare.regR.GetRegID() : ins.type == IMLType::COMPARE_S32 ? ins.op_compare_s32.regR.GetRegID() : ins.op_fpr_compare.regR.GetRegID();
}

static bool PPCRecompilerX64Gen_ps5IsSameCompare(const IMLInstruction& a, const IMLInstruction& b)
{
	if (a.type != b.type)
		return false;
	if (a.type == IMLType::COMPARE)
		return a.op_compare.regA == b.op_compare.regA && a.op_compare.regB == b.op_compare.regB;
	if (a.type == IMLType::COMPARE_S32)
		return a.op_compare_s32.regA == b.op_compare_s32.regA && a.op_compare_s32.immS32 == b.op_compare_s32.immS32;
	return a.op_fpr_compare.regA == b.op_fpr_compare.regA && a.op_fpr_compare.regB == b.op_fpr_compare.regB;
}

static PS5CompareRow PPCRecompilerX64Gen_ps5FindCompareRow(x64GenContext_t* x64GenContext, const IMLInstruction& first)
{
	constexpr sint32 kLongestRow = 24;
	uint32 operands = 0; // general registers; a floating-point compare has none
	if (first.type == IMLType::COMPARE)
		operands = 1u << first.op_compare.regA.GetRegID() | 1u << first.op_compare.regB.GetRegID();
	else if (first.type == IMLType::COMPARE_S32)
		operands = 1u << first.op_compare_s32.regA.GetRegID();
	PS5CompareRow row;
	row.results = 1u << PPCRecompilerX64Gen_ps5CompareResult(first);
	if (row.results & operands)
	{
		row.overwritesOperand = true;
		return row;
	}
	uint32 used = 0; // read or written between the compares: such a register cannot be cleared before the row
	for (sint32 i = 1; i < kLongestRow; i++)
	{
		const IMLInstruction* const ins = x64GenContext->GetNextInstruction(i);
		if (!ins)
			break;
		if (ins->type == IMLType::COMPARE || ins->type == IMLType::COMPARE_S32 || ins->type == IMLType::FPR_COMPARE)
		{
			const uint32 result = 1u << PPCRecompilerX64Gen_ps5CompareResult(*ins);
			if (!PPCRecompilerX64Gen_ps5IsSameCompare(first, *ins) || (result & operands) || (!(result & row.results) && (result & used)))
				break;
			row.results |= result;
			row.count = i + 1;
			continue;
		}
		const bool isCopy = ins->type == IMLType::R_R && ins->operation == IMLOperation::OP_ASSIGN;
		if (ins->type != IMLType::NAME_R && ins->type != IMLType::R_NAME && !isCopy)
			break;
		IMLUsedRegisters usage;
		ins->CheckRegisterUsage(&usage);
		uint32 written = 0;
		bool canPass = true;
		usage.ForEachAccessedGPR([&](IMLReg reg, bool isWritten) {
			if (reg.GetBaseFormat() != IMLRegFormat::I64)
			{
				canPass = canPass && !isWritten; // a store is fine; a load could change what is compared
				return;
			}
			(isWritten ? written : used) |= 1u << reg.GetRegID();
		});
		if (!canPass || (written & (operands | row.results)))
			break;
		used |= written;
	}
	return row;
}

static bool PPCRecompilerX64Gen_ps5IsCompare(const IMLInstruction& ins)
{
	return ins.type == IMLType::COMPARE || ins.type == IMLType::COMPARE_S32 || ins.type == IMLType::FPR_COMPARE;
}

// A compare of the game sets less, greater and equal of a condition field (a floating-point one also unordered), a byte each in memory. Of
// these exactly one is 1, so the field has only a few values and can be stored at once instead of a bit at a time
struct PS5ConditionStore
{
	sint32 field = -1; // none
	bool isUnsigned = false;
};

// Finds the stores and takes them out of the segment, and with them the compares whose result nothing else needs
static PS5ConditionStore PPCRecompilerX64Gen_ps5TakeConditionStore(x64GenContext_t* x64GenContext, const PS5CompareRow& row, bool isFloat)
{
	constexpr sint32 kFurthest = 64; // instruction
	const auto conditionOf = [](const IMLInstruction& ins) {
		return ins.type == IMLType::COMPARE ? ins.op_compare.cond : ins.type == IMLType::COMPARE_S32 ? ins.op_compare_s32.cond : ins.op_fpr_compare.cond;
	};
	const auto conditionBit = [&](const IMLInstruction& ins) -> sint32 {
		switch (conditionOf(ins))
		{
		case IMLCondition::SIGNED_LT:
		case IMLCondition::UNSIGNED_LT:
		case IMLCondition::UNORDERED_LT:
			return 0;
		case IMLCondition::SIGNED_GT:
		case IMLCondition::UNSIGNED_GT:
		case IMLCondition::UNORDERED_GT:
			return 1;
		case IMLCondition::EQ:
		case IMLCondition::UNORDERED_EQ:
			return 2;
		case IMLCondition::UNORDERED_U:
			return 3;
		default:
			return -1;
		}
	};
	const auto accesses = [](const IMLInstruction& ins) {
		std::pair<uint32, uint32> bits{}; // general registers read and written
		IMLUsedRegisters usage;
		ins.CheckRegisterUsage(&usage);
		usage.ForEachAccessedGPR([&](IMLReg reg, bool isWritten) {
			if (reg.GetBaseFormat() == IMLRegFormat::I64)
				(isWritten ? bits.second : bits.first) |= 1u << reg.GetRegID();
		});
		return bits;
	};
	PS5ConditionStore store;
	std::array<sint32, 4> storeOfBit{-1, -1, -1, -1};
	std::array<sint32, 4> compareOfBit{-1, -1, -1, -1};
	std::array<sint32, 16> compareOfRegister; // whose result the register holds
	compareOfRegister.fill(-1);
	bool hasSigned = false;
	bool isFourthStored = isFloat; // for the others it is overwritten here and has to get its own value behind this
	const uint32 needed = isFloat ? 4 : 3;
	uint32 found = 0;
	for (sint32 i = 0; i < kFurthest && !(found == needed && isFourthStored); i++)
	{
		const IMLInstruction* const ins = x64GenContext->GetNextInstruction(i);
		if (!ins || ins->IsSuffixInstruction() || ins->type == IMLType::CALL_IMM || ins->type == IMLType::ATOMIC_CMP_STORE ||
			(ins->type == IMLType::MACRO && ins->operation != IMLOperation::MACRO_COUNT_CYCLES))
			break; // these can look at the guest's state, or it is left to another segment
		if ((ins->type == IMLType::NAME_R || ins->type == IMLType::R_NAME) && ins->op_r_name.name >= PPCREC_NAME_CR && ins->op_r_name.name <= PPCREC_NAME_CR_LAST)
		{
			const sint32 field = (ins->op_r_name.name - PPCREC_NAME_CR) / 4;
			const sint32 bit = (ins->op_r_name.name - PPCREC_NAME_CR) % 4;
			const sint32 compare = ins->type == IMLType::NAME_R ? compareOfRegister[ins->op_r_name.regR.GetRegID()] : -1;
			const bool isOurs = compare >= 0 && conditionBit(*x64GenContext->GetNextInstruction(compare)) == bit;
			if (store.field < 0 && isOurs)
				store.field = field;
			else if (store.field < 0)
				return {}; // it could be the field that is found later
			if (field == store.field)
			{
				if (isOurs && storeOfBit[bit] < 0)
				{
					storeOfBit[bit] = i;
					compareOfBit[bit] = compare;
					found++;
				}
				else if (bit == 3 && !isFloat && ins->type == IMLType::NAME_R)
					isFourthStored = true;
				else
					return {}; // read back, or written with something else
			}
		}
		const uint32 written = accesses(*ins).second;
		for (uint32 reg = 0; reg < 16; reg++)
			if (written >> reg & 1)
				compareOfRegister[reg] = -1;
		if (i < row.count && PPCRecompilerX64Gen_ps5IsCompare(*ins))
		{
			compareOfRegister[PPCRecompilerX64Gen_ps5CompareResult(*ins)] = i;
			const IMLCondition cond = conditionOf(*ins);
			store.isUnsigned |= cond == IMLCondition::UNSIGNED_LT || cond == IMLCondition::UNSIGNED_GT;
			hasSigned |= cond == IMLCondition::SIGNED_LT || cond == IMLCondition::SIGNED_GT;
		}
	}
	if (found != needed || !isFourthStored || (store.isUnsigned && hasSigned))
		return {};
	for (uint32 bit = 0; bit < needed; bit++)
		x64GenContext->GetNextInstruction(storeOfBit[bit])->make_no_op();
	for (uint32 bit = 0; bit < needed; bit++)
	{
		IMLInstruction* const compare = x64GenContext->GetNextInstruction(compareOfBit[bit]);
		const uint32 reg = PPCRecompilerX64Gen_ps5CompareResult(*compare);
		bool isRead = false;
		for (sint32 i = compareOfBit[bit] + 1;; i++)
		{
			const IMLInstruction* const ins = x64GenContext->GetNextInstruction(i);
			if (!ins)
			{
				isRead = x64GenContext->currentSegment->ps5LiveRegisters >> reg & 1;
				break;
			}
			const auto [read, written] = accesses(*ins);
			isRead = read >> reg & 1;
			if (isRead || (written >> reg & 1))
				break;
		}
		if (!isRead)
			compare->make_no_op();
	}
	return store;
}

static void PPCRecompilerX64Gen_ps5CompareRow(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext, x64GenContext_t* x64GenContext, IMLInstruction* firstCompare, const PS5CompareRow& row)
{
	const IMLInstruction copyOfFirst = *firstCompare; // it may be taken out
	const IMLInstruction* const first = &copyOfFirst;
	auto* const emitter = x64GenContext->emitter;
	const bool isFloat = first->type == IMLType::FPR_COMPARE;
	const PS5ConditionStore together = PPCRecompilerX64Gen_ps5TakeConditionStore(x64GenContext, row, isFloat);
	uint32 results = 0;
	bool hasFloatResult = false;
	for (sint32 i = 0; i < row.count; i++)
	{
		const IMLInstruction& ins = *x64GenContext->GetNextInstruction(i);
		if (!PPCRecompilerX64Gen_ps5IsCompare(ins))
			continue;
		results |= 1u << PPCRecompilerX64Gen_ps5CompareResult(ins);
		hasFloatResult |= isFloat;
	}
	for (uint32 reg = 0; reg < 16; reg++)
		if (results >> reg & 1)
			emitter->XOR_dd((x86Assembler64::GPR32)reg, (x86Assembler64::GPR32)reg);
	if (isFloat)
	{
		if (together.field < 0)
			emitter->XOR_dd((x86Assembler64::GPR32)REG_RESV_TEMP, (x86Assembler64::GPR32)REG_RESV_TEMP);
		x64Gen_ucomisd_xmmReg_xmmReg(x64GenContext, _regF64(first->op_fpr_compare.regA), _regF64(first->op_fpr_compare.regB));
	}
	else if (first->type == IMLType::COMPARE)
		emitter->CMP_dd(_reg32(first->op_compare.regA), _reg32(first->op_compare.regB));
	else if (const sint32 imm = first->op_compare_s32.immS32; imm == 0)
		emitter->TEST_dd(_reg32(first->op_compare_s32.regA), _reg32(first->op_compare_s32.regA)); // the same flags as CMP with 0
	else if (imm == (sint8)imm)
		emitter->CMP_di8(_reg32(first->op_compare_s32.regA), (sint8)imm);
	else
		emitter->CMP_di32(_reg32(first->op_compare_s32.regA), imm);
	if (together.field >= 0)
	{
		// one of the values below, for "equal" unless another condition holds. None of these changes the flags
		const auto takeIf = [&](X86Cond cond, uint32 bit) {
			// CMOVcc R14D, [R15+offset]
			x64Gen_writeU8(x64GenContext, 0x45);
			x64Gen_writeU8(x64GenContext, 0x0F);
			x64Gen_writeU8(x64GenContext, 0x40 | (uint8)cond);
			x64Gen_writeU8(x64GenContext, 0xB7);
			x64Gen_writeU32(x64GenContext, (uint32)(offsetof(PPCRecompilerInstanceData_t, _ps5ConditionFields) + sizeof(uint32) * bit));
		};
		static_assert(REG_RESV_TEMP == X86_REG_R14 && REG_RESV_RECDATA == X86_REG_R15);
		emitter->MOV_di32((x86Assembler64::GPR32)REG_RESV_TEMP, 1u << 16);
		takeIf(isFloat || together.isUnsigned ? X86_CONDITION_B : X86_CONDITION_L, 0);
		takeIf(isFloat || together.isUnsigned ? X86_CONDITION_NBE : X86_CONDITION_NLE, 1);
		if (isFloat)
			takeIf(X86_CONDITION_PE, 3); // last: it comes with the flags of "below" and "equal"
		x64Emit_mov_mem32_reg64(x64GenContext, REG_RESV_HCPU, HCPU_OFFSET(cr) + 4 * together.field, REG_RESV_TEMP);
		if (hasFloatResult)
			emitter->MOV_di32((x86Assembler64::GPR32)REG_RESV_TEMP, 0);
	}
	for (sint32 i = 0; i < row.count; i++)
	{
		IMLInstruction* const ins = x64GenContext->GetNextInstruction(i);
		if (ins->type == IMLType::NO_OP)
			continue;
		if (ins->type == IMLType::NAME_R)
			PPCRecompilerX64Gen_imlInstruction_name_r(PPCRecFunction, ppcImlGenContext, x64GenContext, ins);
		else if (ins->type == IMLType::R_NAME)
			PPCRecompilerX64Gen_imlInstruction_r_name(PPCRecFunction, ppcImlGenContext, x64GenContext, ins);
		else if (ins->type == IMLType::R_R)
			PPCRecompilerX64Gen_imlInstruction_r_r(PPCRecFunction, ppcImlGenContext, x64GenContext, ins);
		else if (!isFloat)
			emitter->SETcc_b(_x86Cond(ins->type == IMLType::COMPARE ? ins->op_compare.cond : ins->op_compare_s32.cond), (x86Assembler64::GPR8_REX)PPCRecompilerX64Gen_ps5CompareResult(*ins));
		else
		{
			const auto regR = _reg8(ins->op_fpr_compare.regR);
			bool orUnordered = false; // the flag is also set for operands that have no order, where the result is 0
			switch (ins->op_fpr_compare.cond)
			{
			case IMLCondition::UNORDERED_GT:
				emitter->SETcc_b(X86_CONDITION_NBE, regR);
				break;
			case IMLCondition::UNORDERED_U:
				emitter->SETcc_b(X86_CONDITION_PE, regR);
				break;
			case IMLCondition::UNORDERED_LT:
				emitter->SETcc_b(X86_CONDITION_B, regR);
				orUnordered = true;
				break;
			case IMLCondition::UNORDERED_EQ:
				emitter->SETcc_b(X86_CONDITION_Z, regR);
				orUnordered = true;
				break;
			default:
				cemu_assert_unimplemented();
			}
			if (orUnordered)
			{
				// CMOVPE regR, 0: unlike AND it leaves the flags to the next result
				x64Gen_writeU8(x64GenContext, 0x40 | (regR >= 8 ? 4 : 0) | (REG_RESV_TEMP >= 8 ? 1 : 0));
				x64Gen_writeU8(x64GenContext, 0x0F);
				x64Gen_writeU8(x64GenContext, 0x4A);
				x64Gen_writeU8(x64GenContext, 0xC0 | (regR & 7) << 3 | (REG_RESV_TEMP & 7));
			}
		}
	}
}
#endif

bool PPCRecompilerX64Gen_imlInstruction_compare_x(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext, x64GenContext_t* x64GenContext, IMLInstruction* imlInstruction, sint32& extraInstructionsProcessed)
{
	extraInstructionsProcessed = 0;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	if (const PS5CompareRow row = PPCRecompilerX64Gen_ps5FindCompareRow(x64GenContext, *imlInstruction); !row.overwritesOperand)
	{
		PPCRecompilerX64Gen_ps5CompareRow(PPCRecFunction, ppcImlGenContext, x64GenContext, imlInstruction, row);
		extraInstructionsProcessed = row.count - 1;
		return true;
	}
#endif
	boost::container::static_vector<IMLInstruction*, 4> compareInstructions;
	compareInstructions.push_back(imlInstruction);
	for(sint32 i=1; i<4; i++)
	{
		IMLInstruction* nextIns = x64GenContext->GetNextInstruction(i);
		if(!nextIns || !PPCRecompilerX64Gen_IsSameCompare(imlInstruction, nextIns))
			break;
		compareInstructions.push_back(nextIns);
	}
	auto OperandOverlapsWithR = [&](IMLInstruction* ins) -> bool
	{
		cemu_assert_debug(ins->type == IMLType::COMPARE || ins->type == IMLType::COMPARE_S32);
		if(ins->type == IMLType::COMPARE)
			return _reg32_from_reg8(_reg8(ins->op_compare.regR)) == _reg32(ins->op_compare.regA) || _reg32_from_reg8(_reg8(ins->op_compare.regR)) == _reg32(ins->op_compare.regB);
		else /* IMLType::COMPARE_S32 */
			return _reg32_from_reg8(_reg8(ins->op_compare_s32.regR)) == _reg32(ins->op_compare_s32.regA);
	};
	auto GetRegR = [](IMLInstruction* insn)
	{
		return insn->type == IMLType::COMPARE ? _reg32_from_reg8(_reg8(insn->op_compare.regR)) : _reg32_from_reg8(_reg8(insn->op_compare_s32.regR));
	};
	// prefer XOR method for zeroing out registers if possible
	for(auto& it : compareInstructions)
	{
		if(OperandOverlapsWithR(it))
			continue;
		auto regR = GetRegR(it);
		x64GenContext->emitter->XOR_dd(regR, regR); // zero bytes unaffected by SETcc
	}
	// emit the compare instruction
	if(imlInstruction->type == IMLType::COMPARE)
	{
		auto regA = _reg32(imlInstruction->op_compare.regA);
		auto regB = _reg32(imlInstruction->op_compare.regB);
		x64GenContext->emitter->CMP_dd(regA, regB);
	}
	else if(imlInstruction->type == IMLType::COMPARE_S32)
	{
		auto regA = _reg32(imlInstruction->op_compare_s32.regA);
		sint32 imm = imlInstruction->op_compare_s32.immS32;
		x64GenContext->emitter->CMP_di32(regA, imm);
	}
	// emit the SETcc instructions
	for(auto& it : compareInstructions)
	{
		auto regR = _reg8(it->op_compare.regR);
		X86Cond cond = _x86Cond(it->op_compare.cond);
		if(OperandOverlapsWithR(it))
			x64GenContext->emitter->MOV_di32(_reg32_from_reg8(regR), 0);
		x64GenContext->emitter->SETcc_b(cond, regR);
	}
	extraInstructionsProcessed = (sint32)compareInstructions.size() - 1;
	return true;
}

bool PPCRecompilerX64Gen_imlInstruction_cjump2(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext, x64GenContext_t* x64GenContext, IMLInstruction* imlInstruction, IMLSegment* imlSegment)
{
	auto regBool = _reg8(imlInstruction->op_conditional_jump.registerBool);
	bool mustBeTrue = imlInstruction->op_conditional_jump.mustBeTrue;
	x64GenContext->emitter->TEST_bb(regBool, regBool);
	PPCRecompilerX64Gen_rememberRelocatableOffset(x64GenContext, imlSegment->nextSegmentBranchTaken);
	x64GenContext->emitter->Jcc_j32(mustBeTrue ? X86_CONDITION_NZ : X86_CONDITION_Z, 0);
	return true;
}

void PPCRecompilerX64Gen_imlInstruction_x86_eflags_jcc(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext, x64GenContext_t* x64GenContext, IMLInstruction* imlInstruction, IMLSegment* imlSegment)
{
	X86Cond cond = _x86Cond(imlInstruction->op_x86_eflags_jcc.cond, imlInstruction->op_x86_eflags_jcc.invertedCondition);
	PPCRecompilerX64Gen_rememberRelocatableOffset(x64GenContext, imlSegment->nextSegmentBranchTaken);
	x64GenContext->emitter->Jcc_j32(cond, 0);
}

bool PPCRecompilerX64Gen_imlInstruction_jump2(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext, x64GenContext_t* x64GenContext, IMLInstruction* imlInstruction, IMLSegment* imlSegment)
{
	if (imlSegment->nextSegmentBranchTaken == x64GenContext->followingSegment)
		return true; // its code comes next
	PPCRecompilerX64Gen_rememberRelocatableOffset(x64GenContext, imlSegment->nextSegmentBranchTaken);
	x64GenContext->emitter->JMP_j32(0);
	return true;
}

bool PPCRecompilerX64Gen_imlInstruction_r_r_s32(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext, x64GenContext_t* x64GenContext, IMLInstruction* imlInstruction)
{
	auto regR = _reg32(imlInstruction->op_r_r_s32.regR);
	auto regA = _reg32(imlInstruction->op_r_r_s32.regA);
	uint32 immS32 = imlInstruction->op_r_r_s32.immS32;

	if( imlInstruction->operation == IMLOperation::OP_ADD )
	{
		uint32 immU32 = (uint32)imlInstruction->op_r_r_s32.immS32;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		if (regR != regA)
		{
			PPCRecompilerX64Gen_ps5Lea(x64GenContext, regR, regA, (sint32)immU32);
			return true;
		}
#endif
		if(regR != regA)
			x64Gen_mov_reg64Low32_reg64Low32(x64GenContext, regR, regA);
		x64Gen_add_reg64Low32_imm32(x64GenContext, regR, (uint32)immU32);
	}
	else if (imlInstruction->operation == IMLOperation::OP_SUB)
	{
		if (regR != regA)
			x64Gen_mov_reg64Low32_reg64Low32(x64GenContext, regR, regA);
		x64Gen_sub_reg64Low32_imm32(x64GenContext, regR, immS32);
	}
	else if (imlInstruction->operation == IMLOperation::OP_AND ||
		imlInstruction->operation == IMLOperation::OP_OR ||
		imlInstruction->operation == IMLOperation::OP_XOR)
	{
		if (regR != regA)
			x64Gen_mov_reg64Low32_reg64Low32(x64GenContext, regR, regA);
		if (imlInstruction->operation == IMLOperation::OP_AND)
			x64Gen_and_reg64Low32_imm32(x64GenContext, regR, immS32);
		else if (imlInstruction->operation == IMLOperation::OP_OR)
			x64Gen_or_reg64Low32_imm32(x64GenContext, regR, immS32);
		else // XOR
			x64Gen_xor_reg64Low32_imm32(x64GenContext, regR, immS32);
	}
	else if( imlInstruction->operation == IMLOperation::OP_MULTIPLY_SIGNED )
	{
		// registerResult = registerOperand * immS32
		sint32 immS32 = (uint32)imlInstruction->op_r_r_s32.immS32;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		if (immS32 == (sint8)immS32)
			x64GenContext->emitter->IMUL_ddi8(regR, regA, (sint8)immS32);
		else
			x64GenContext->emitter->IMUL_ddi32(regR, regA, immS32);
		return true;
#endif
		x64Gen_mov_reg64_imm64(x64GenContext, REG_RESV_TEMP, (sint64)immS32); // todo: Optimize
		if( regR != regA )
			x64Gen_mov_reg64Low32_reg64Low32(x64GenContext, regR, regA);
		x64Gen_imul_reg64Low32_reg64Low32(x64GenContext, regR, REG_RESV_TEMP);
	}
	else if (imlInstruction->operation == IMLOperation::OP_LEFT_SHIFT ||
		imlInstruction->operation == IMLOperation::OP_RIGHT_SHIFT_U ||
		imlInstruction->operation == IMLOperation::OP_RIGHT_SHIFT_S)
	{
		if( regA != regR )
			x64Gen_mov_reg64Low32_reg64Low32(x64GenContext, regR, regA);
		if (imlInstruction->operation == IMLOperation::OP_LEFT_SHIFT)
			x64Gen_shl_reg64Low32_imm8(x64GenContext, regR, imlInstruction->op_r_r_s32.immS32);
		else if (imlInstruction->operation == IMLOperation::OP_RIGHT_SHIFT_U)
			x64Gen_shr_reg64Low32_imm8(x64GenContext, regR, imlInstruction->op_r_r_s32.immS32);
		else // RIGHT_SHIFT_S
			x64Gen_sar_reg64Low32_imm8(x64GenContext, regR, imlInstruction->op_r_r_s32.immS32);
	}
	else
	{
		debug_printf("PPCRecompilerX64Gen_imlInstruction_r_r_s32(): Unsupported operation 0x%x\n", static_cast<uint32>(imlInstruction->operation));
		return false;
	}
	return true;
}

bool PPCRecompilerX64Gen_imlInstruction_r_r_s32_carry(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext, x64GenContext_t* x64GenContext, IMLInstruction* imlInstruction)
{
	auto regR = _reg32(imlInstruction->op_r_r_s32_carry.regR);
	auto regA = _reg32(imlInstruction->op_r_r_s32_carry.regA);
	sint32 immS32 = imlInstruction->op_r_r_s32_carry.immS32;
	auto regCarry = _reg32(imlInstruction->op_r_r_s32_carry.regCarry);
	cemu_assert_debug(regCarry != regR); // we dont allow two different outputs sharing the same register

	bool delayCarryInit = regCarry == regA;

	switch (imlInstruction->operation)
	{
	case IMLOperation::OP_ADD:
		if(!delayCarryInit)
			x64GenContext->emitter->XOR_dd(regCarry, regCarry);
		if (regR != regA)
			x64GenContext->emitter->MOV_dd(regR, regA);
		x64GenContext->emitter->ADD_di32(regR, immS32);
		if(delayCarryInit)
			x64GenContext->emitter->MOV_di32(regCarry, 0);
		x64GenContext->emitter->SETcc_b(X86_CONDITION_B, _reg8_from_reg32(regCarry));
		break;
	case IMLOperation::OP_ADD_WITH_CARRY:
		// assumes that carry is already correctly initialized as 0 or 1
		cemu_assert_debug(regCarry != regR);
		if (regR != regA)
			x64GenContext->emitter->MOV_dd(regR, regA);
		x64GenContext->emitter->BT_du8(regCarry, 0); // copy carry register to x86 carry flag
		x64GenContext->emitter->ADC_di32(regR, immS32);
		x64GenContext->emitter->SETcc_b(X86_CONDITION_B, _reg8_from_reg32(regCarry));
		break;
	default:
		cemu_assert_unimplemented();
		return false;
	}
	return true;
}

bool PPCRecompilerX64Gen_imlInstruction_conditionalJumpCycleCheck(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext, x64GenContext_t* x64GenContext, IMLInstruction* imlInstruction)
{
	// some tests (all performed on a i7-4790K)
	// 1) DEC [mem] + JNS has significantly worse performance than BT + JNC (probably due to additional memory write and direct dependency)
	// 2) CMP [mem], 0 + JG has about equal (or slightly worse) performance than BT + JNC

	// BT
	x64Gen_bt_mem8(x64GenContext, REG_RESV_HCPU, HCPU_OFFSET(remainingCycles), 31); // check if negative
	cemu_assert_debug(x64GenContext->currentSegment->GetBranchTaken());
	PPCRecompilerX64Gen_rememberRelocatableOffset(x64GenContext, x64GenContext->currentSegment->GetBranchTaken());
	x64Gen_jmpc_far(x64GenContext, X86_CONDITION_CARRY, 0);
	return true;
}

void PPCRecompilerX64Gen_imlInstruction_r_name(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext, x64GenContext_t* x64GenContext, IMLInstruction* imlInstruction)
{
	uint32 name = imlInstruction->op_r_name.name;
	if (imlInstruction->op_r_name.regR.GetBaseFormat() == IMLRegFormat::I64)
	{
		auto regR = _reg64(imlInstruction->op_r_name.regR);
		if (name >= PPCREC_NAME_R0 && name < PPCREC_NAME_R0 + 32)
		{
			x64Emit_mov_reg64_mem32(x64GenContext, regR, REG_RESV_HCPU, HCPU_OFFSET(gpr) + sizeof(uint32) * (name - PPCREC_NAME_R0));
		}
		else if (name >= PPCREC_NAME_SPR0 && name < PPCREC_NAME_SPR0 + 999)
		{
			sint32 sprIndex = (name - PPCREC_NAME_SPR0);
			if (sprIndex == SPR_LR)
				x64Emit_mov_reg64_mem32(x64GenContext, regR, REG_RESV_HCPU, HCPU_OFFSET(spr.LR));
			else if (sprIndex == SPR_CTR)
				x64Emit_mov_reg64_mem32(x64GenContext, regR, REG_RESV_HCPU, HCPU_OFFSET(spr.CTR));
			else if (sprIndex == SPR_XER)
				x64Emit_mov_reg64_mem32(x64GenContext, regR, REG_RESV_HCPU, HCPU_OFFSET(spr.XER));
			else if (sprIndex >= SPR_UGQR0 && sprIndex <= SPR_UGQR7)
			{
				sint32 memOffset = HCPU_OFFSET(spr.UGQR) + sizeof(PPCInterpreter_t::spr.UGQR[0]) * (sprIndex - SPR_UGQR0);
				x64Emit_mov_reg64_mem32(x64GenContext, regR, REG_RESV_HCPU, memOffset);
			}
			else
				assert_dbg();
		}
		else if (name >= PPCREC_NAME_TEMPORARY && name < PPCREC_NAME_TEMPORARY + 4)
		{
			x64Emit_mov_reg64_mem32(x64GenContext, regR, REG_RESV_HCPU, HCPU_OFFSET(temporaryGPR_reg) + sizeof(uint32) * (name - PPCREC_NAME_TEMPORARY));
		}
		else if (name == PPCREC_NAME_XER_CA)
		{
			x64Emit_movZX_reg64_mem8(x64GenContext, regR, REG_RESV_HCPU, HCPU_OFFSET(xer_ca));
		}
		else if (name == PPCREC_NAME_XER_SO)
		{
			x64Emit_movZX_reg64_mem8(x64GenContext, regR, REG_RESV_HCPU, HCPU_OFFSET(xer_so));
		}
		else if (name >= PPCREC_NAME_CR && name <= PPCREC_NAME_CR_LAST)
		{
			x64Emit_movZX_reg64_mem8(x64GenContext, regR, REG_RESV_HCPU, HCPU_OFFSET(cr) + (name - PPCREC_NAME_CR));
		}
		else if (name == PPCREC_NAME_CPU_MEMRES_EA)
		{
			x64Emit_mov_reg64_mem32(x64GenContext, regR, REG_RESV_HCPU, HCPU_OFFSET(reservedMemAddr));
		}
		else if (name == PPCREC_NAME_CPU_MEMRES_VAL)
		{
			x64Emit_mov_reg64_mem32(x64GenContext, regR, REG_RESV_HCPU, HCPU_OFFSET(reservedMemValue));
		}
		else
			assert_dbg();
	}
	else if (imlInstruction->op_r_name.regR.GetBaseFormat() == IMLRegFormat::F64)
	{
		auto regR = _regF64(imlInstruction->op_r_name.regR);
		if (name >= PPCREC_NAME_FPR_HALF && name < (PPCREC_NAME_FPR_HALF + 64))
		{
			sint32 regIndex = (name - PPCREC_NAME_FPR_HALF) / 2;
			sint32 pairIndex = (name - PPCREC_NAME_FPR_HALF) % 2;
			x64Gen_movsd_xmmReg_memReg64(x64GenContext, regR, REG_RESV_HCPU, HCPU_OFFSET(fpr) + sizeof(FPR_t) * regIndex + pairIndex * sizeof(double));
		}
		else if (name >= PPCREC_NAME_TEMPORARY_FPR0 && name < (PPCREC_NAME_TEMPORARY_FPR0 + 8))
		{
			x64Gen_movupd_xmmReg_memReg128(x64GenContext, regR, REG_RESV_HCPU, HCPU_OFFSET(temporaryFPR) + sizeof(FPR_t) * (name - PPCREC_NAME_TEMPORARY_FPR0));
		}
		else
		{
			cemu_assert_debug(false);
		}
	}
	else
		DEBUG_BREAK;

}

void PPCRecompilerX64Gen_imlInstruction_name_r(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext, x64GenContext_t* x64GenContext, IMLInstruction* imlInstruction)
{
	uint32 name = imlInstruction->op_r_name.name;
	
	if (imlInstruction->op_r_name.regR.GetBaseFormat() == IMLRegFormat::I64)
	{
		auto regR = _reg64(imlInstruction->op_r_name.regR);
		if (name >= PPCREC_NAME_R0 && name < PPCREC_NAME_R0 + 32)
		{
			x64Emit_mov_mem32_reg64(x64GenContext, REG_RESV_HCPU, HCPU_OFFSET(gpr) + sizeof(uint32) * (name - PPCREC_NAME_R0), regR);
		}
		else if (name >= PPCREC_NAME_SPR0 && name < PPCREC_NAME_SPR0 + 999)
		{
			uint32 sprIndex = (name - PPCREC_NAME_SPR0);
			if (sprIndex == SPR_LR)
				x64Emit_mov_mem32_reg64(x64GenContext, REG_RESV_HCPU, HCPU_OFFSET(spr.LR), regR);
			else if (sprIndex == SPR_CTR)
				x64Emit_mov_mem32_reg64(x64GenContext, REG_RESV_HCPU, HCPU_OFFSET(spr.CTR), regR);
			else if (sprIndex == SPR_XER)
				x64Emit_mov_mem32_reg64(x64GenContext, REG_RESV_HCPU, HCPU_OFFSET(spr.XER), regR);
			else if (sprIndex >= SPR_UGQR0 && sprIndex <= SPR_UGQR7)
			{
				sint32 memOffset = HCPU_OFFSET(spr.UGQR) + sizeof(PPCInterpreter_t::spr.UGQR[0]) * (sprIndex - SPR_UGQR0);
				x64Emit_mov_mem32_reg64(x64GenContext, REG_RESV_HCPU, memOffset, regR);
			}
			else
				assert_dbg();
		}
		else if (name >= PPCREC_NAME_TEMPORARY && name < PPCREC_NAME_TEMPORARY + 4)
		{
			x64Emit_mov_mem32_reg64(x64GenContext, REG_RESV_HCPU, HCPU_OFFSET(temporaryGPR_reg) + sizeof(uint32) * (name - PPCREC_NAME_TEMPORARY), regR);
		}
		else if (name == PPCREC_NAME_XER_CA)
		{
			x64GenContext->emitter->MOV_bb_l(REG_RESV_HCPU, HCPU_OFFSET(xer_ca), X86_REG_NONE, 0, _reg8_from_reg64(regR));
		}
		else if (name == PPCREC_NAME_XER_SO)
		{
			x64GenContext->emitter->MOV_bb_l(REG_RESV_HCPU, HCPU_OFFSET(xer_so), X86_REG_NONE, 0, _reg8_from_reg64(regR));
		}
		else if (name >= PPCREC_NAME_CR && name <= PPCREC_NAME_CR_LAST)
		{
			x64GenContext->emitter->MOV_bb_l(REG_RESV_HCPU, HCPU_OFFSET(cr) + (name - PPCREC_NAME_CR), X86_REG_NONE, 0, _reg8_from_reg64(regR));
		}
		else if (name == PPCREC_NAME_CPU_MEMRES_EA)
		{
			x64Emit_mov_mem32_reg64(x64GenContext, REG_RESV_HCPU, HCPU_OFFSET(reservedMemAddr), regR);
		}
		else if (name == PPCREC_NAME_CPU_MEMRES_VAL)
		{
			x64Emit_mov_mem32_reg64(x64GenContext, REG_RESV_HCPU, HCPU_OFFSET(reservedMemValue), regR);
		}
		else
			assert_dbg();
	}
	else if (imlInstruction->op_r_name.regR.GetBaseFormat() == IMLRegFormat::F64)
	{
		auto regR = _regF64(imlInstruction->op_r_name.regR);
		uint32 name = imlInstruction->op_r_name.name;
		if (name >= PPCREC_NAME_FPR_HALF && name < (PPCREC_NAME_FPR_HALF + 64))
		{
			sint32 regIndex = (name - PPCREC_NAME_FPR_HALF) / 2;
			sint32 pairIndex = (name - PPCREC_NAME_FPR_HALF) % 2;
			x64Gen_movsd_memReg64_xmmReg(x64GenContext, regR, REG_RESV_HCPU, HCPU_OFFSET(fpr) + sizeof(FPR_t) * regIndex + (pairIndex ? sizeof(double) : 0));
		}
		else if (name >= PPCREC_NAME_TEMPORARY_FPR0 && name < (PPCREC_NAME_TEMPORARY_FPR0 + 8))
		{
			x64Gen_movupd_memReg128_xmmReg(x64GenContext, regR, REG_RESV_HCPU, HCPU_OFFSET(temporaryFPR) + sizeof(FPR_t) * (name - PPCREC_NAME_TEMPORARY_FPR0));
		}
		else
		{
			cemu_assert_debug(false);
		}
	}
	else
		DEBUG_BREAK;


}

uint8* codeMemoryBlock = nullptr;
sint32 codeMemoryBlockIndex = 0;
sint32 codeMemoryBlockSize = 0;

std::mutex mtx_allocExecutableMemory;
static std::vector<std::pair<uint8*, size_t>> s_codeMemoryBlocks;

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: the code memory of titles that ended, for the next one
static std::vector<std::pair<uint8*, size_t>> s_ps5SpareCodeBlocks;
#endif

uint8* PPCRecompilerX86_allocateExecutableMemory(sint32 size)
{
	std::lock_guard<std::mutex> lck(mtx_allocExecutableMemory);
	if( codeMemoryBlockIndex+size > codeMemoryBlockSize )
	{
		// allocate new block
		codeMemoryBlockSize = std::max(1024*1024*4, size+1024); // 4MB (or more if the function is larger than 4MB)
		codeMemoryBlockIndex = 0;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		// PS5: one an earlier title used, if there is one of this size
		const auto spare = std::find_if(s_ps5SpareCodeBlocks.begin(), s_ps5SpareCodeBlocks.end(), [](const auto& block) { return block.second >= (size_t)codeMemoryBlockSize; });
		if (spare != s_ps5SpareCodeBlocks.end())
		{
			codeMemoryBlock = spare->first;
			codeMemoryBlockSize = (sint32)spare->second;
			s_ps5SpareCodeBlocks.erase(spare);
		}
		else
#endif
		codeMemoryBlock = (uint8*)MemMapper::AllocateMemory(nullptr, codeMemoryBlockSize, MemMapper::PAGE_PERMISSION::P_RWX);
		s_codeMemoryBlocks.emplace_back(codeMemoryBlock, (size_t)codeMemoryBlockSize);
	}
	uint8* codeMem = codeMemoryBlock + codeMemoryBlockIndex;
	codeMemoryBlockIndex += size;
	// pad to 4 byte alignment
	while (codeMemoryBlockIndex & 3)
	{
		codeMemoryBlock[codeMemoryBlockIndex] = 0x90;
		codeMemoryBlockIndex++;
	}
	return codeMem;
}

// at the title's end: all code of its functions, and the entry and exit code, which the next init makes anew
void PPCRecompilerX64_freeExecutableMemory()
{
	std::lock_guard<std::mutex> lck(mtx_allocExecutableMemory);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	s_ps5SpareCodeBlocks.insert(s_ps5SpareCodeBlocks.begin(), s_codeMemoryBlocks.begin(), s_codeMemoryBlocks.end());
#else
	for (auto& [block, size] : s_codeMemoryBlocks)
		MemMapper::FreeMemory(block, size, false);
#endif
	s_codeMemoryBlocks.clear();
	codeMemoryBlock = nullptr;
	codeMemoryBlockIndex = 0;
	codeMemoryBlockSize = 0;
}

// The processor expects a call to return to the code right behind it. Where the code goes on after a call can also be reached from
// elsewhere in the function, there is a segment of its own for the return, at the end of the list: it comes behind the call instead
static IMLVector<IMLSegment*> PPCRecompilerX64Gen_orderSegments(ppcImlGenContext_t* ppcImlGenContext)
{
	const auto& segments = ppcImlGenContext->segmentList2;
	IMLVector<IMLSegment*> order;
	order.reserve(segments.size());
	IMLMap<uint32, IMLSegment*> movable; // by the address it is entered at
	for (IMLSegment* segment : segments)
	{
		if (segment->isEnterable && segment->list_prevSegments.empty() && !segment->nextSegmentBranchNotTaken && segment->HasSuffixInstruction())
			movable.try_emplace(segment->enterPPCAddress, segment);
	}
	if (movable.empty())
	{
		order.assign(segments.begin(), segments.end());
		return order;
	}
	IMLVector<uint8> isPlaced(segments.size());
	for (size_t i = 0; i < segments.size(); i++)
		segments[i]->momentaryIndex = (sint32)i;
	for (size_t i = 0; i < segments.size(); i++)
	{
		IMLSegment* segment = segments[i];
		while (segment && !isPlaced[segment->momentaryIndex])
		{
			isPlaced[segment->momentaryIndex] = 1;
			order.push_back(segment);
			uint32 returnAddress = 0;
			if (segment->HasSuffixInstruction())
			{
				const IMLInstruction& last = segment->imlList.back();
				if (last.type == IMLType::MACRO && last.operation == IMLOperation::MACRO_BL)
					returnAddress = last.op_macro.param + 4;
				else if (last.type == IMLType::MACRO && last.operation == IMLOperation::MACRO_B_TO_REG && last.op_macro.paramU16 == (uint16)BranchToRegKind::CALL)
					returnAddress = last.op_macro.param2;
			}
			const auto it = returnAddress ? movable.find(returnAddress) : movable.end();
			segment = it != movable.end() ? it->second : nullptr;
		}
	}
	return order;
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: the distance of a jump to another segment is not known yet when its code is made, so there is room for a long one. Most are near: they
// get the short form and all code behind them moves up. Returns the size of the code that is left; relocateOffsetTable2 holds the rest
static size_t PPCRecompilerX64Gen_ps5ShortenJumps(x64GenContext_t* x64GenContext, ppcImlGenContext_t* ppcImlGenContext)
{
	struct Cut
	{
		uint32 offset; // of the jump
		uint32 length; // of its long form
		uint32 removedBefore; // bytes, by the cuts in front of this one
		IMLSegment* target;
	};
	uint8* const code = x64GenContext->emitter->GetBufferPtr();
	const size_t size = x64GenContext->emitter->GetBuffer().size_bytes();
	IMLVector<Cut> cuts;
	IMLVector<x64RelocEntry_t> remaining;
	uint32 removed = 0;
	for (const auto& reloc : x64GenContext->relocateOffsetTable2)
	{
		IMLSegment* const target = (IMLSegment*)reloc.extraInfo;
		const uint32 length = code[reloc.offset] == 0xE9 ? 5 : 6;
		const sint32 distance = (sint32)target->x64Offset - (sint32)reloc.offset; // without a later cut in between, which only brings them closer
		if (distance > 0 ? distance - (sint32)length > 127 : distance - 2 < -128)
		{
			remaining.push_back(reloc);
			continue;
		}
		cemu_assert(cuts.empty() || cuts.back().offset < reloc.offset);
		cuts.push_back({(uint32)reloc.offset, length, removed, target});
		removed += length - 2;
	}
	if (cuts.empty())
		return size;
	const auto moved = [&](uint32 offset) -> uint32 {
		const auto it = std::upper_bound(cuts.begin(), cuts.end(), offset, [](uint32 value, const Cut& cut) { return value < cut.offset + cut.length; });
		return offset - (it == cuts.end() ? removed : it->removedBefore);
	};
	for (IMLSegment* segment : ppcImlGenContext->segmentList2)
		segment->x64Offset = moved(segment->x64Offset);
	uint32 to = 0;
	uint32 from = 0;
	const auto keepUntil = [&](uint32 end) {
		memmove(code + to, code + from, end - from);
		to += end - from;
		from = end;
	};
	for (const Cut& cut : cuts)
	{
		keepUntil(cut.offset);
		const sint32 distance = (sint32)cut.target->x64Offset - (sint32)(to + 2);
		cemu_assert(distance >= -128 && distance <= 127);
		code[to] = cut.length == 5 ? 0xEB : 0x70 | (code[from + 1] & 0xF);
		code[to + 1] = (uint8)distance;
		to += 2;
		from += cut.length;
	}
	keepUntil((uint32)size);
	const IMLVector<std::pair<sint32, sint32>> localJumps = std::move(x64GenContext->m_localJumps);
	x64GenContext->m_localJumps.clear();
	for (const auto& [jump, destination] : localJumps)
		PPCRecompilerX64Gen_redirectRelativeJump(x64GenContext, moved(jump), moved(destination));
	for (auto& reloc : remaining)
		reloc.offset = moved(reloc.offset);
	x64GenContext->relocateOffsetTable2 = std::move(remaining);
	return to;
}
#endif

bool PPCRecompiler_generateX64Code(PPCRecFunction_t* PPCRecFunction, ppcImlGenContext_t* ppcImlGenContext)
{
	x64GenContext_t x64GenContext{};

	// generate iml instruction code
	bool codeGenerationFailed = false;
	const IMLVector<IMLSegment*> segmentOrder = PPCRecompilerX64Gen_orderSegments(ppcImlGenContext);
	for (size_t segmentIndex = 0; segmentIndex < segmentOrder.size(); segmentIndex++)
	{
		IMLSegment* segIt = segmentOrder[segmentIndex];
		x64GenContext.currentSegment = segIt;
		x64GenContext.followingSegment = segmentIndex + 1 < segmentOrder.size() ? segmentOrder[segmentIndex + 1] : nullptr;
		segIt->x64Offset = x64GenContext.emitter->GetWriteIndex();
		for(size_t i=0; i<segIt->imlList.size(); i++)
		{
			x64GenContext.m_currentInstructionEmitIndex = i;
			IMLInstruction* imlInstruction = segIt->imlList.data() + i;

			if( imlInstruction->type == IMLType::R_NAME )
			{
				PPCRecompilerX64Gen_imlInstruction_r_name(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction);
			}
			else if( imlInstruction->type == IMLType::NAME_R )
			{
				PPCRecompilerX64Gen_imlInstruction_name_r(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction);
			}
			else if( imlInstruction->type == IMLType::R_R )
			{
				if( PPCRecompilerX64Gen_imlInstruction_r_r(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction) == false )
					codeGenerationFailed = true;
			}
			else if (imlInstruction->type == IMLType::R_S32)
			{
				if (PPCRecompilerX64Gen_imlInstruction_r_s32(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction) == false)
					codeGenerationFailed = true;
			}
			else if (imlInstruction->type == IMLType::R_R_S32)
			{
				if (PPCRecompilerX64Gen_imlInstruction_r_r_s32(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction) == false)
					codeGenerationFailed = true;
			}
			else if (imlInstruction->type == IMLType::R_R_S32_CARRY)
			{
				if (PPCRecompilerX64Gen_imlInstruction_r_r_s32_carry(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction) == false)
					codeGenerationFailed = true;
			}
			else if (imlInstruction->type == IMLType::R_R_R)
			{
				if (PPCRecompilerX64Gen_imlInstruction_r_r_r(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction) == false)
					codeGenerationFailed = true;
			}
			else if (imlInstruction->type == IMLType::R_R_R_CARRY)
			{
				if (PPCRecompilerX64Gen_imlInstruction_r_r_r_carry(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction) == false)
					codeGenerationFailed = true;
			}
			else if (imlInstruction->type == IMLType::COMPARE || imlInstruction->type == IMLType::COMPARE_S32)
			{
				sint32 extraInstructionsProcessed;
				PPCRecompilerX64Gen_imlInstruction_compare_x(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction, extraInstructionsProcessed);
				i += extraInstructionsProcessed;
			}
			else if (imlInstruction->type == IMLType::CONDITIONAL_JUMP)
			{
				if (PPCRecompilerX64Gen_imlInstruction_cjump2(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction, segIt) == false)
					codeGenerationFailed = true;
			}
			else if(imlInstruction->type == IMLType::X86_EFLAGS_JCC)
			{
				PPCRecompilerX64Gen_imlInstruction_x86_eflags_jcc(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction, segIt);
			}
			else if (imlInstruction->type == IMLType::JUMP)
			{
				if (PPCRecompilerX64Gen_imlInstruction_jump2(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction, segIt) == false)
					codeGenerationFailed = true;
			}
			else if( imlInstruction->type == IMLType::CJUMP_CYCLE_CHECK )
			{
				PPCRecompilerX64Gen_imlInstruction_conditionalJumpCycleCheck(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction);
			}
			else if( imlInstruction->type == IMLType::MACRO )
			{
				if( PPCRecompilerX64Gen_imlInstruction_macro(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction) == false )
				{
					codeGenerationFailed = true;
				}
			}
			else if( imlInstruction->type == IMLType::LOAD )
			{
				if( PPCRecompilerX64Gen_imlInstruction_load(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction, false) == false )
				{
					codeGenerationFailed = true;
				}
			}
			else if( imlInstruction->type == IMLType::LOAD_INDEXED )
			{
				if( PPCRecompilerX64Gen_imlInstruction_load(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction, true) == false )
				{
					codeGenerationFailed = true;
				}
			}
			else if( imlInstruction->type == IMLType::STORE )
			{
				if( PPCRecompilerX64Gen_imlInstruction_store(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction, false) == false )
				{
					codeGenerationFailed = true;
				}
			}
			else if( imlInstruction->type == IMLType::STORE_INDEXED )
			{
				if( PPCRecompilerX64Gen_imlInstruction_store(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction, true) == false )
				{
					codeGenerationFailed = true;
				}
			}
			else if (imlInstruction->type == IMLType::ATOMIC_CMP_STORE)
			{
				PPCRecompilerX64Gen_imlInstruction_atomic_cmp_store(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction);
			}
			else if (imlInstruction->type == IMLType::CALL_IMM)
			{
				PPCRecompilerX64Gen_imlInstruction_call_imm(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction);
			}
			else if( imlInstruction->type == IMLType::NO_OP )
			{
				// no op
			}
			else if( imlInstruction->type == IMLType::FPR_LOAD )
			{
				if( PPCRecompilerX64Gen_imlInstruction_fpr_load(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction, false) == false )
				{
					codeGenerationFailed = true;
				}
			}
			else if( imlInstruction->type == IMLType::FPR_LOAD_INDEXED )
			{
				if( PPCRecompilerX64Gen_imlInstruction_fpr_load(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction, true) == false )
				{
					codeGenerationFailed = true;
				}
			}
			else if( imlInstruction->type == IMLType::FPR_STORE )
			{
				if( PPCRecompilerX64Gen_imlInstruction_fpr_store(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction, false) == false )
				{
					codeGenerationFailed = true;
				}
			}
			else if( imlInstruction->type == IMLType::FPR_STORE_INDEXED )
			{
				if( PPCRecompilerX64Gen_imlInstruction_fpr_store(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction, true) == false )
				{
					codeGenerationFailed = true;
				}
			}
			else if( imlInstruction->type == IMLType::FPR_R_R )
			{
				PPCRecompilerX64Gen_imlInstruction_fpr_r_r(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction);		
			}
			else if( imlInstruction->type == IMLType::FPR_R_R_R )
			{
				PPCRecompilerX64Gen_imlInstruction_fpr_r_r_r(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction);		
			}
			else if( imlInstruction->type == IMLType::FPR_R_R_R_R )
			{
				PPCRecompilerX64Gen_imlInstruction_fpr_r_r_r_r(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction);		
			}
			else if( imlInstruction->type == IMLType::FPR_R )
			{
				PPCRecompilerX64Gen_imlInstruction_fpr_r(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction);		
			}
			else if (imlInstruction->type == IMLType::FPR_COMPARE)
			{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
				const PS5CompareRow row = PPCRecompilerX64Gen_ps5FindCompareRow(&x64GenContext, *imlInstruction);
				PPCRecompilerX64Gen_ps5CompareRow(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction, row);
				i += row.count - 1;
#else
				PPCRecompilerX64Gen_imlInstruction_fpr_compare(PPCRecFunction, ppcImlGenContext, &x64GenContext, imlInstruction);
#endif
			}
			else
			{
				debug_printf("PPCRecompiler_generateX64Code(): Unsupported iml type 0x%x\n", static_cast<uint32>(imlInstruction->type));
				assert_dbg();
			}
		}
	}
	// handle failed code generation
	if( codeGenerationFailed )
	{
		return false;
	}
	for (auto& emitColdCode : x64GenContext.m_coldCode)
		emitColdCode(&x64GenContext);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	const size_t codeSize = PPCRecompilerX64Gen_ps5ShortenJumps(&x64GenContext, ppcImlGenContext);
#else
	const size_t codeSize = x64GenContext.emitter->GetBuffer().size_bytes();
#endif
	// allocate executable memory
	uint8* executableMemory = PPCRecompilerX86_allocateExecutableMemory(codeSize);
	size_t baseAddress = (size_t)executableMemory;
	// fix relocs
	for(auto& relocIt : x64GenContext.relocateOffsetTable2)
	{
		// search for segment that starts with this offset
		uint32 ppcOffset = (uint32)(size_t)relocIt.extraInfo;
		uint32 x64Offset = 0xFFFFFFFF;

		IMLSegment* destSegment = (IMLSegment*)relocIt.extraInfo;
		x64Offset = destSegment->x64Offset;

		uint32 relocBase = relocIt.offset;
		uint8* relocInstruction = x64GenContext.emitter->GetBufferPtr()+relocBase;
		if( relocInstruction[0] == 0x0F && (relocInstruction[1] >= 0x80 && relocInstruction[1] <= 0x8F) )
		{
			// Jcc relativeImm32
			sint32 distanceNearJump = (sint32)((baseAddress + x64Offset) - (baseAddress + relocBase + 2));
			if (distanceNearJump >= -128 && distanceNearJump < 127) // disabled
			{
				// convert to near Jcc
				*(uint8*)(relocInstruction + 0) = (uint8)(relocInstruction[1]-0x80 + 0x70);
				// patch offset
				*(uint8*)(relocInstruction + 1) = (uint8)distanceNearJump;
				// replace unused 4 bytes with NOP instruction
				relocInstruction[2] = 0x0F;
				relocInstruction[3] = 0x1F;
				relocInstruction[4] = 0x40;
				relocInstruction[5] = 0x00;
			}
			else
			{
				// patch offset
				*(uint32*)(relocInstruction + 2) = (uint32)((baseAddress + x64Offset) - (baseAddress + relocBase + 6));
			}
		}
		else if( relocInstruction[0] == 0xE9 )
		{
			// JMP relativeImm32
			*(uint32*)(relocInstruction+1) = (uint32)((baseAddress+x64Offset)-(baseAddress+relocBase+5));
		}
		else
			assert_dbg();
	}

	// copy code to executable memory
	std::span<uint8> codeBuffer = x64GenContext.emitter->GetBuffer().first(codeSize);
	memcpy(executableMemory, codeBuffer.data(), codeBuffer.size_bytes());
	// set code
	PPCRecFunction->x86Code = executableMemory;
	PPCRecFunction->x86Size = codeBuffer.size_bytes();
	return true;
}

static void* s_enterRecompilerCodeExit = nullptr;

void PPCRecompilerX64Gen_generateEnterRecompilerCode()
{
	x64GenContext_t x64GenContext{};

	// start of recompiler entry function
#if defined(__PROSPERO__) || defined(CEMU_PS5_ABI_ON_HOST)
	// PS5: called with the SysV convention: the two arguments arrive in RDI and RSI, the code below wants them in RCX and RDX
	x64Gen_mov_reg64_reg64(&x64GenContext, X86_REG_RCX, X86_REG_RDI);
	x64Gen_mov_reg64_reg64(&x64GenContext, X86_REG_RDX, X86_REG_RSI);
#endif
	x64Gen_push_reg64(&x64GenContext, X86_REG_RBX);
	x64Gen_push_reg64(&x64GenContext, X86_REG_RBP);
	x64Gen_push_reg64(&x64GenContext, X86_REG_RDI);
	x64Gen_push_reg64(&x64GenContext, X86_REG_RSI);
	x64Gen_push_reg64(&x64GenContext, X86_REG_R12);
	x64Gen_push_reg64(&x64GenContext, X86_REG_R13);
	x64Gen_push_reg64(&x64GenContext, X86_REG_R14);
	x64Gen_push_reg64(&x64GenContext, X86_REG_R15);
	x64Gen_sub_reg64_imm32(&x64GenContext, X86_REG_RSP, 8 + 16 * 10 + 8);
	for (sint32 i = 0; i < 10; i++)
		x64Gen_movupd_memReg128_xmmReg(&x64GenContext, 6 + i, X86_REG_ESP, 8 + 16 * i);
	x64Emit_mov_mem64_reg64(&x64GenContext, X86_REG_RDX, offsetof(PPCInterpreter_t, rspTemp), X86_REG_RSP);

	// MOV RSP, RDX (ppc interpreter instance)
	x64Gen_mov_reg64_reg64(&x64GenContext, REG_RESV_HCPU, X86_REG_RDX);
	x64Gen_add_reg64_imm32(&x64GenContext, REG_RESV_HCPU, HCPU_BIAS);
	// MOV R15, ppcRecompilerInstanceData
	x64Gen_mov_reg64_imm64(&x64GenContext, REG_RESV_RECDATA, (uint64)ppcRecompilerInstanceData);
	// MOV R13, memory_base
	x64Gen_mov_reg64_imm64(&x64GenContext, REG_RESV_MEMBASE, (uint64)memory_base);

	//JMP recFunc
	x64Gen_jmp_reg64(&x64GenContext, X86_REG_RCX); // call argument 1

	uint32 exitOffset = x64GenContext.emitter->GetWriteIndex();
	//recompilerExit1:
	for (sint32 i = 0; i < 10; i++)
		x64Gen_movupd_xmmReg_memReg128(&x64GenContext, 6 + i, X86_REG_ESP, 8 + 16 * i);
	x64Gen_add_reg64_imm32(&x64GenContext, X86_REG_RSP, 8 + 16 * 10 + 8);
	x64Gen_pop_reg64(&x64GenContext, X86_REG_R15);
	x64Gen_pop_reg64(&x64GenContext, X86_REG_R14);
	x64Gen_pop_reg64(&x64GenContext, X86_REG_R13);
	x64Gen_pop_reg64(&x64GenContext, X86_REG_R12);
	x64Gen_pop_reg64(&x64GenContext, X86_REG_RSI);
	x64Gen_pop_reg64(&x64GenContext, X86_REG_RDI);
	x64Gen_pop_reg64(&x64GenContext, X86_REG_RBP);
	x64Gen_pop_reg64(&x64GenContext, X86_REG_RBX);
	// RET
	x64Gen_ret(&x64GenContext);

	uint8* executableMemory = PPCRecompilerX86_allocateExecutableMemory(x64GenContext.emitter->GetBuffer().size_bytes());
	// copy code to executable memory
	memcpy(executableMemory, x64GenContext.emitter->GetBuffer().data(), x64GenContext.emitter->GetBuffer().size_bytes());
	PPCRecompiler_enterRecompilerCode = (void ATTR_MS_ABI (*)(uint64,uint64))executableMemory;
	s_enterRecompilerCodeExit = executableMemory + exitOffset;
}


void* PPCRecompilerX64Gen_generateLeaveRecompilerCode()
{
	x64GenContext_t x64GenContext{};

	// update instruction pointer
	// LR is in EDX
	x64Emit_mov_mem32_reg32(&x64GenContext, REG_RESV_HCPU, HCPU_OFFSET(instructionPointer), X86_REG_EDX);
	// MOV RSP, [hCPU->rspTemp]
	x64Emit_mov_reg64_mem64(&x64GenContext, X86_REG_RSP, REG_RESV_HCPU, HCPU_OFFSET(rspTemp));
	// JMP recompilerExit1
	x64Gen_mov_reg64_imm64(&x64GenContext, X86_REG_RAX, (uint64)s_enterRecompilerCodeExit);
	x64Gen_jmp_reg64(&x64GenContext, X86_REG_RAX);

	uint8* executableMemory = PPCRecompilerX86_allocateExecutableMemory(x64GenContext.emitter->GetBuffer().size_bytes());
	// copy code to executable memory
	memcpy(executableMemory, x64GenContext.emitter->GetBuffer().data(), x64GenContext.emitter->GetBuffer().size_bytes());
	return executableMemory;
}

void PPCRecompilerX64Gen_generateRecompilerInterfaceFunctions()
{
	PPCRecompilerX64Gen_generateEnterRecompilerCode();
	PPCRecompiler_leaveRecompilerCode_unvisited = (void ATTR_MS_ABI (*)())PPCRecompilerX64Gen_generateLeaveRecompilerCode();
	PPCRecompiler_leaveRecompilerCode_visited = (void ATTR_MS_ABI (*)())PPCRecompilerX64Gen_generateLeaveRecompilerCode();
	cemu_assert_debug(PPCRecompiler_leaveRecompilerCode_unvisited != PPCRecompiler_leaveRecompilerCode_visited);
}

