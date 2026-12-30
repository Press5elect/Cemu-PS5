#include "Cafe/HW/Espresso/Interpreter/PPCInterpreterInternal.h"
#include "Cafe/HW/Espresso/Recompiler/IML/IML.h"
#include "Cafe/HW/Espresso/Recompiler/IML/IMLInstruction.h"

#include "../PPCRecompiler.h"
#include "../PPCRecompilerIml.h"
#include "../BackendX64/BackendX64.h"

#include "Common/FileStream.h"

#include <boost/container/static_vector.hpp>
#include <boost/container/small_vector.hpp>
#include <boost/dynamic_bitset.hpp>

IMLReg _FPRRegFromID(IMLRegID regId)
{
	return IMLReg(IMLRegFormat::F64, IMLRegFormat::F64, 0, regId);
}

void PPCRecompiler_optimizeDirectFloatCopiesScanForward(ppcImlGenContext_t* ppcImlGenContext, IMLSegment* imlSegment, sint32 imlIndexLoad, IMLReg fprReg)
{
	IMLRegID fprIndex = fprReg.GetRegID();

	IMLInstruction* imlInstructionLoad = imlSegment->imlList.data() + imlIndexLoad;
	if (imlInstructionLoad->op_storeLoad.flags2.notExpanded)
		return;
	boost::container::static_vector<sint32, 4> trackedMoves; // only track up to 4 copies
	IMLUsedRegisters registersUsed;
	sint32 scanRangeEnd = std::min<sint32>(imlIndexLoad + 25, imlSegment->imlList.size()); // don't scan too far (saves performance and also the chances we can merge the load+store become low at high distances)
	bool foundMatch = false;
	sint32 lastStore = -1;
	for (sint32 i = imlIndexLoad + 1; i < scanRangeEnd; i++)
	{
		IMLInstruction* imlInstruction = imlSegment->imlList.data() + i;
		if (imlInstruction->IsSuffixInstruction())
			break;
		// check if FPR is stored
		if ((imlInstruction->type == IMLType::FPR_STORE || imlInstruction->type == IMLType::FPR_STORE_INDEXED) &&
			(imlInstruction->op_storeLoad.mode == PPCREC_FPR_ST_MODE_SINGLE || imlInstruction->op_storeLoad.mode == PPCREC_FPR_ST_MODE_SINGLE_FTZ))
		{
			if (imlInstruction->op_storeLoad.registerData.GetRegID() == fprIndex)
			{
				if (foundMatch == false)
				{
					// flag the load-single instruction as "don't expand" (leave single value as-is)
					imlInstructionLoad->op_storeLoad.flags2.notExpanded = true;
				}
				// also set the flag for the store instruction
				IMLInstruction* imlInstructionStore = imlInstruction;
				imlInstructionStore->op_storeLoad.flags2.notExpanded = true;

				foundMatch = true;
				lastStore = i + 1;

				continue;
			}
		}
		// if the FPR is copied then keep track of it. We can expand the copies instead of the original
		if (imlInstruction->type == IMLType::FPR_R_R && imlInstruction->operation == IMLOperation::OP_FPR_ASSIGN && imlInstruction->op_fpr_r_r.regA.GetRegID() == fprIndex)
		{
			if (imlInstruction->op_fpr_r_r.regR.GetRegID() == fprIndex)
			{
				// unexpected no-op
				break;
			}
			if (trackedMoves.size() >= trackedMoves.capacity())
			{
				// we cant track any more moves, expand here
				lastStore = i;
				break;
			}
			trackedMoves.push_back(i);
			continue;
		}
		// check if FPR is overwritten
		imlInstruction->CheckRegisterUsage(&registersUsed);
		if (registersUsed.writtenGPR1.IsValidAndSameRegID(fprIndex) || registersUsed.writtenGPR2.IsValidAndSameRegID(fprIndex))
			break;
		if (registersUsed.readGPR1.IsValidAndSameRegID(fprIndex))
			break;
		if (registersUsed.readGPR2.IsValidAndSameRegID(fprIndex))
			break;
		if (registersUsed.readGPR3.IsValidAndSameRegID(fprIndex))
			break;
		if (registersUsed.readGPR4.IsValidAndSameRegID(fprIndex))
			break;
	}

	if (foundMatch)
	{
		// insert expand instructions for each target register of a move
		sint32 positionBias = 0;
		for (auto& trackedMove : trackedMoves)
		{
			sint32 realPosition = trackedMove + positionBias;
			IMLInstruction* imlMoveInstruction = imlSegment->imlList.data() + realPosition;
			if (realPosition >= lastStore)
				break; // expand is inserted before this move
			else
				lastStore++;

			cemu_assert_debug(imlMoveInstruction->type == IMLType::FPR_R_R && imlMoveInstruction->op_fpr_r_r.regA.GetRegID() == fprIndex);
			cemu_assert_debug(imlMoveInstruction->op_fpr_r_r.regA.GetRegFormat() == IMLRegFormat::F64);
			auto dstReg = imlMoveInstruction->op_fpr_r_r.regR;
			IMLInstruction* newExpand = PPCRecompiler_insertInstruction(imlSegment, realPosition+1); // one after the move
			newExpand->make_fpr_r(IMLOperation::OP_FPR_EXPAND_F32_TO_F64, dstReg);
			positionBias++;
		}
		// insert expand instruction after store
		IMLInstruction* newExpand = PPCRecompiler_insertInstruction(imlSegment, lastStore);
		newExpand->make_fpr_r(IMLOperation::OP_FPR_EXPAND_F32_TO_F64, _FPRRegFromID(fprIndex));
	}
}

/*
* Scans for patterns:
* <Load sp float into register f>
* <Random unrelated instructions>
* <Store sp float from register f>
* For these patterns the store and load is modified to work with un-extended values (float remains as float, no double conversion)
* The float->double extension is then executed later
* Advantages:
* Keeps denormals and other special float values intact
* Slightly improves performance
*/
void IMLOptimizer_OptimizeDirectFloatCopies(ppcImlGenContext_t* ppcImlGenContext)
{
	for (IMLSegment* segIt : ppcImlGenContext->segmentList2)
	{
		for (sint32 i = 0; i < segIt->imlList.size(); i++)
		{
			IMLInstruction* imlInstruction = segIt->imlList.data() + i;
			if (imlInstruction->type == IMLType::FPR_LOAD && imlInstruction->op_storeLoad.mode == PPCREC_FPR_LD_MODE_SINGLE)
			{
				PPCRecompiler_optimizeDirectFloatCopiesScanForward(ppcImlGenContext, segIt, i, imlInstruction->op_storeLoad.registerData);
			}
			else if (imlInstruction->type == IMLType::FPR_LOAD_INDEXED && imlInstruction->op_storeLoad.mode == PPCREC_FPR_LD_MODE_SINGLE)
			{
				PPCRecompiler_optimizeDirectFloatCopiesScanForward(ppcImlGenContext, segIt, i, imlInstruction->op_storeLoad.registerData);
			}
		}
	}
}

void PPCRecompiler_optimizeDirectIntegerCopiesScanForward(ppcImlGenContext_t* ppcImlGenContext, IMLSegment* imlSegment, sint32 imlIndexLoad, IMLReg gprReg)
{
	cemu_assert_debug(gprReg.GetBaseFormat() == IMLRegFormat::I64); // todo - proper handling required for non-standard sizes
	cemu_assert_debug(gprReg.GetRegFormat() == IMLRegFormat::I32);

	IMLRegID gprIndex = gprReg.GetRegID();
	IMLInstruction* imlInstructionLoad = imlSegment->imlList.data() + imlIndexLoad;
	if ( imlInstructionLoad->op_storeLoad.flags2.swapEndian == false )
		return;
	bool foundMatch = false;
	IMLUsedRegisters registersUsed;
	sint32 scanRangeEnd = std::min<sint32>(imlIndexLoad + 25, imlSegment->imlList.size()); // don't scan too far (saves performance and also the chances we can merge the load+store become low at high distances)
	sint32 i = imlIndexLoad + 1;
	for (; i < scanRangeEnd; i++)
	{
		IMLInstruction* imlInstruction = imlSegment->imlList.data() + i;
		if (imlInstruction->IsSuffixInstruction())
			break;
		// check if GPR is stored
		if ((imlInstruction->type == IMLType::STORE && imlInstruction->op_storeLoad.copyWidth == 32 ) )
		{
			if (imlInstruction->op_storeLoad.registerMem.GetRegID() == gprIndex)
				break;
			if (imlInstruction->op_storeLoad.registerData.GetRegID() == gprIndex)
			{
				IMLInstruction* imlInstructionStore = imlInstruction;
				if (foundMatch == false)
				{
					// switch the endian swap flag for the load instruction
					imlInstructionLoad->op_storeLoad.flags2.swapEndian = !imlInstructionLoad->op_storeLoad.flags2.swapEndian;
					foundMatch = true;
				}
				// switch the endian swap flag for the store instruction
				imlInstructionStore->op_storeLoad.flags2.swapEndian = !imlInstructionStore->op_storeLoad.flags2.swapEndian;
				// keep scanning
				continue;
			}
		}
		// check if GPR is accessed
		imlInstruction->CheckRegisterUsage(&registersUsed);
		if (registersUsed.readGPR1.IsValidAndSameRegID(gprIndex) ||
			registersUsed.readGPR2.IsValidAndSameRegID(gprIndex) ||
			registersUsed.readGPR3.IsValidAndSameRegID(gprIndex))
		{
			break;
		}
		if (registersUsed.IsBaseGPRWritten(gprReg))
			return; // GPR overwritten, we don't need to byte swap anymore
	}
	if (foundMatch)
	{
		PPCRecompiler_insertInstruction(imlSegment, i)->make_r_r(IMLOperation::OP_ENDIAN_SWAP, gprReg, gprReg);
	}
}

/*
* Scans for patterns:
* <Load sp integer into register r>
* <Random unrelated instructions>
* <Store sp integer from register r>
* For these patterns the store and load is modified to work with non-swapped values
* The big_endian->little_endian conversion is then executed later
* Advantages:
* Slightly improves performance
*/
void IMLOptimizer_OptimizeDirectIntegerCopies(ppcImlGenContext_t* ppcImlGenContext)
{
	for (IMLSegment* segIt : ppcImlGenContext->segmentList2)
	{
		for (sint32 i = 0; i < segIt->imlList.size(); i++)
		{
			IMLInstruction* imlInstruction = segIt->imlList.data() + i;
			if (imlInstruction->type == IMLType::LOAD && imlInstruction->op_storeLoad.copyWidth == 32 && imlInstruction->op_storeLoad.flags2.swapEndian )
			{
				PPCRecompiler_optimizeDirectIntegerCopiesScanForward(ppcImlGenContext, segIt, i, imlInstruction->op_storeLoad.registerData);
			}
		}
	}
}

IMLName PPCRecompilerImlGen_GetRegName(ppcImlGenContext_t* ppcImlGenContext, IMLReg reg);

sint32 _getGQRIndexFromRegister(ppcImlGenContext_t* ppcImlGenContext, IMLReg gqrReg)
{
	if (gqrReg.IsInvalid())
		return -1;
	sint32 namedReg = PPCRecompilerImlGen_GetRegName(ppcImlGenContext, gqrReg);
	if (namedReg >= (PPCREC_NAME_SPR0 + SPR_UGQR0) && namedReg <= (PPCREC_NAME_SPR0 + SPR_UGQR7))
	{
		return namedReg - (PPCREC_NAME_SPR0 + SPR_UGQR0);
	}
	else
	{
		cemu_assert_suspicious();
	}
	return -1;
}

bool PPCRecompiler_isUGQRValueKnown(ppcImlGenContext_t* ppcImlGenContext, sint32 gqrIndex, uint32& gqrValue)
{
	// the default configuration is:
	// UGQR0 = 0x00000000
	// UGQR2 = 0x00040004
	// UGQR3 = 0x00050005
	// UGQR4 = 0x00060006
	// UGQR5 = 0x00070007
	// but games are free to modify UGQR2 to UGQR7 it seems.
	// no game modifies UGQR0 so it's safe enough to optimize for the default value
	// Ideally we would do some kind of runtime tracking and second recompilation to create fast paths for PSQ_L/PSQ_ST but thats todo
	if (gqrIndex == 0)
		gqrValue = 0x00000000;
	else
		return false;
	return true;
}

// analyses register dependencies across the entire function
// a set of registers. The number of registers a function uses is small (rarely more than 64)
class IMLRegisterBits
{
  public:
	IMLRegisterBits(uint64* words, size_t wordCount) : m_words(words), m_wordCount(wordCount) {}

	bool contains(IMLRegID id) const { return (m_words[GetWord(id)] >> (id % 64)) & 1; }
	void insert(IMLRegID id) { m_words[GetWord(id)] |= 1ull << (id % 64); }
	void erase(IMLRegID id) { m_words[GetWord(id)] &= ~(1ull << (id % 64)); }

	void InsertUpTo(IMLRegID maxId)
	{
		for (uint32 i = 0; i <= maxId; i++)
			insert((IMLRegID)i);
	}

	void InsertAll(const IMLRegisterBits& other)
	{
		for (size_t i = 0; i < m_wordCount; i++)
			m_words[i] |= other.m_words[i];
	}

	// returns true if one of them is new
	bool InsertAllExcept(const IMLRegisterBits& other, const IMLRegisterBits& except)
	{
		uint64 added = 0;
		for (size_t i = 0; i < m_wordCount; i++)
		{
			const uint64 before = m_words[i];
			m_words[i] |= other.m_words[i] & ~except.m_words[i];
			added |= m_words[i] ^ before;
		}
		return added != 0;
	}

  private:
	size_t GetWord(IMLRegID id) const
	{
		cemu_assert(id / 64 < m_wordCount);
		return id / 64;
	}

	uint64* m_words;
	size_t m_wordCount;
};

// per segment this will generate information about which registers need to be preserved and which ones don't (e.g. are overwritten)
class IMLOptimizerRegIOAnalysis
{
  public:
	// constructor with segment pointer list as span
	IMLOptimizerRegIOAnalysis(std::span<IMLSegment*> segmentList, uint32 maxRegId) : m_segmentList(segmentList), m_maxRegId(maxRegId), m_wordCount(maxRegId / 64 + 1)
	{
		m_words.resize((segmentList.size() * 3 + 1) * m_wordCount);
	}

	// registers which are modified in this segment
	IMLRegisterBits GetWritten(size_t segmentIndex) { return GetBits(segmentIndex * 3); }
	// registers which are read in this segment before they are written (importing value from previous segments)
	IMLRegisterBits GetImported(size_t segmentIndex) { return GetBits(segmentIndex * 3 + 1); }
	// registers which are not read or written in this segment, but are imported into a later segment (propagated info)
	IMLRegisterBits GetForward(size_t segmentIndex) { return GetBits(segmentIndex * 3 + 2); }

	// calculate which registers are imported (read-before-written) and forwarded (read-before-written by a later segment) per segment
	// then in a second step propagate the dependencies across linked segments
	void ComputeDepedencies()
	{
		uint32 index = 0;
		for(auto& seg : m_segmentList)
		{
			seg->momentaryIndex = index;
			IMLRegisterBits written = GetWritten(index);
			IMLRegisterBits imported = GetImported(index);
			index++;
			for(auto& instr : seg->imlList)
			{
				IMLUsedRegisters registerUsage;
				instr.CheckRegisterUsage(&registerUsage);
				// registers are considered imported if they are read before being written in this seg
				registerUsage.ForEachReadGPR([&](IMLReg gprReg) {
					IMLRegID gprId = gprReg.GetRegID();
					if (!written.contains(gprId))
						imported.insert(gprId);
				});
				registerUsage.ForEachWrittenGPR([&](IMLReg gprReg) {
					written.insert(gprReg.GetRegID());
				});
			}
		}
		// for every exit segment, import all registers
		for(auto& seg : m_segmentList)
		{
			if (!seg->nextSegmentIsUncertain)
				continue;
			if(seg->deadCodeEliminationHintSeg)
				continue;
			GetImported(seg->momentaryIndex).InsertUpTo(m_maxRegId);
		}
		// broadcast dependencies across segment chains
		IMLVector<uint32> segmentsToUpdate;
		IMLVector<uint8> isQueued(m_segmentList.size(), 1);
		segmentsToUpdate.reserve(m_segmentList.size());
		for (uint32 i = 0; i < m_segmentList.size(); i++)
			segmentsToUpdate.push_back(i);
		while(!segmentsToUpdate.empty())
		{
			const uint32 segId = segmentsToUpdate.back();
			segmentsToUpdate.pop_back();
			isQueued[segId] = 0;
			// forward regImported and regForward to earlier segments into their regForward, unless the register is written
			auto& curSeg = m_segmentList[segId];
			const auto forwardTo = [&](IMLSegment* prevSeg) {
				const uint32 prevId = prevSeg->momentaryIndex;
				IMLRegisterBits forward = GetForward(prevId);
				bool prevSegChanged = forward.InsertAllExcept(GetImported(segId), GetWritten(prevId));
				prevSegChanged |= forward.InsertAllExcept(GetForward(segId), GetWritten(prevId));
				if (prevSegChanged && !isQueued[prevId])
				{
					isQueued[prevId] = 1;
					segmentsToUpdate.push_back(prevId);
				}
			};
			for(auto& prevSeg : curSeg->list_prevSegments)
				forwardTo(prevSeg);
			// same for hint links
			for(auto& prevSeg : curSeg->list_deadCodeHintBy)
				forwardTo(prevSeg);
		}
	}

	// the set is only good until the next call
	IMLRegisterBits GetRegistersNeededAtEndOfSegment(IMLSegment& seg)
	{
		IMLRegisterBits regsNeeded = GetBits(m_segmentList.size() * 3);
		std::fill(m_words.end() - m_wordCount, m_words.end(), 0);
		const auto addNeededBy = [&](IMLSegment* nextSeg) {
			regsNeeded.InsertAll(GetImported(nextSeg->momentaryIndex));
			regsNeeded.InsertAll(GetForward(nextSeg->momentaryIndex));
		};
		if(seg.nextSegmentIsUncertain)
		{
			if(seg.deadCodeEliminationHintSeg)
				addNeededBy(seg.deadCodeEliminationHintSeg);
			else
				regsNeeded.InsertUpTo(m_maxRegId); // add all regs
			return regsNeeded;
		}
		if(seg.nextSegmentBranchTaken)
			addNeededBy(seg.nextSegmentBranchTaken);
		if(seg.nextSegmentBranchNotTaken)
			addNeededBy(seg.nextSegmentBranchNotTaken);
		return regsNeeded;
	}

	bool IsRegisterNeededAtEndOfSegment(IMLSegment& seg, IMLRegID regId)
	{
		const auto isNeededBy = [&](IMLSegment* nextSeg) {
			return GetImported(nextSeg->momentaryIndex).contains(regId) || GetForward(nextSeg->momentaryIndex).contains(regId);
		};
		if(seg.nextSegmentIsUncertain)
			return !seg.deadCodeEliminationHintSeg || isNeededBy(seg.deadCodeEliminationHintSeg);
		if(seg.nextSegmentBranchTaken && isNeededBy(seg.nextSegmentBranchTaken))
			return true;
		return seg.nextSegmentBranchNotTaken && isNeededBy(seg.nextSegmentBranchNotTaken);
	}

  private:
	IMLRegisterBits GetBits(size_t index) { return IMLRegisterBits(m_words.data() + index * m_wordCount, m_wordCount); }

	std::span<IMLSegment*> m_segmentList;
	uint32 m_maxRegId;
	size_t m_wordCount;
	IMLVector<uint64> m_words; // three sets for each segment, and one for GetRegistersNeededAtEndOfSegment
};

// scan backwards starting from index and return the index of the first found instruction which writes to the given register (by id)
sint32 IMLUtil_FindInstructionWhichWritesRegister(IMLSegment& seg, sint32 startIndex, IMLReg reg, sint32 maxScanDistance = -1)
{
	sint32 endIndex = std::max<sint32>(startIndex - maxScanDistance, 0);
	for (sint32 i = startIndex; i >= endIndex; i--)
	{
		IMLInstruction& imlInstruction = seg.imlList[i];
		IMLUsedRegisters registersUsed;
		imlInstruction.CheckRegisterUsage(&registersUsed);
		if (registersUsed.IsBaseGPRWritten(reg))
			return i;
	}
	return -1;
}

// returns true if the instruction can safely be moved while keeping ordering constraints and data dependencies intact
// initialIndex is inclusive, targetIndex is exclusive
bool IMLUtil_CanMoveInstructionTo(IMLSegment& seg, sint32 initialIndex, sint32 targetIndex)
{
	boost::container::static_vector<IMLRegID, 8> regsWritten;
	boost::container::static_vector<IMLRegID, 8> regsRead;
	// get list of read and written registers
	IMLUsedRegisters registersUsed;
	seg.imlList[initialIndex].CheckRegisterUsage(&registersUsed);
	registersUsed.ForEachAccessedGPR([&](IMLReg reg, bool isWritten) {
		if (isWritten)
			regsWritten.push_back(reg.GetRegID());
		else
			regsRead.push_back(reg.GetRegID());
	});
	// check all the instructions inbetween
	if(initialIndex < targetIndex)
	{
		sint32 scanStartIndex = initialIndex+1; // +1 to skip the moving instruction itself
		sint32 scanEndIndex = targetIndex;
		for (sint32 i = scanStartIndex; i < scanEndIndex; i++)
		{
			IMLUsedRegisters registersUsed;
			seg.imlList[i].CheckRegisterUsage(&registersUsed);
			// in order to be able to move an instruction past another instruction, any of the read registers must not be modified (written)
			// and any of it's written registers must not be read
			bool canMove = true;
			registersUsed.ForEachAccessedGPR([&](IMLReg reg, bool isWritten) {
				IMLRegID regId = reg.GetRegID();
				if (!isWritten)
					canMove = canMove && std::find(regsWritten.begin(), regsWritten.end(), regId) == regsWritten.end();
				else
					canMove = canMove && std::find(regsRead.begin(), regsRead.end(), regId) == regsRead.end();
			});
			if(!canMove)
				return false;
		}
	}
	else
	{
		cemu_assert_unimplemented(); // backwards scan is todo
		return false;
	}
	return true;
}

sint32 IMLUtil_CountRegisterReadsInRange(IMLSegment& seg, sint32 scanStartIndex, sint32 scanEndIndex, IMLRegID regId)
{
	cemu_assert_debug(scanStartIndex <= scanEndIndex);
	cemu_assert_debug(scanEndIndex < seg.imlList.size());
	sint32 count = 0;
	for (sint32 i = scanStartIndex; i <= scanEndIndex; i++)
	{
		IMLUsedRegisters registersUsed;
		seg.imlList[i].CheckRegisterUsage(&registersUsed);
		registersUsed.ForEachReadGPR([&](IMLReg reg) {
			if (reg.GetRegID() == regId)
				count++;
		});
	}
	return count;
}

// move instruction from one index to another
// instruction will be inserted before the instruction at targetIndex
// returns the new instruction index of the moved instruction
sint32 IMLUtil_MoveInstructionTo(IMLSegment& seg, sint32 initialIndex, sint32 targetIndex)
{
	cemu_assert_debug(initialIndex != targetIndex);
	IMLInstruction temp = seg.imlList[initialIndex];
	if (initialIndex < targetIndex)
	{
		cemu_assert_debug(targetIndex > 0);
		targetIndex--;
		for(size_t i=initialIndex; i<targetIndex; i++)
			seg.imlList[i] = seg.imlList[i+1];
		seg.imlList[targetIndex] = temp;
		return targetIndex;
	}
	else
	{
		cemu_assert_unimplemented(); // testing needed
		std::copy(seg.imlList.begin() + targetIndex, seg.imlList.begin() + initialIndex, seg.imlList.begin() + targetIndex + 1);
		seg.imlList[targetIndex] = temp;
		return targetIndex;
	}
}

// x86 specific
bool IMLOptimizerX86_ModifiesEFlags(IMLInstruction& inst)
{
	// this is a very conservative implementation. There are more cases but this is good enough for now
	if(inst.type == IMLType::NAME_R || inst.type == IMLType::R_NAME)
		return false;
	if((inst.type == IMLType::R_R || inst.type == IMLType::R_S32) && inst.operation == IMLOperation::OP_ASSIGN)
		return false;
	return true; // if we dont know for sure, assume it does
}

void IMLOptimizer_DebugPrintSeg(ppcImlGenContext_t& ppcImlGenContext, IMLSegment& seg)
{
	printf("----------------\n");
	IMLDebug_DumpSegment(&ppcImlGenContext, &seg);
	fflush(stdout);
}

void IMLOptimizer_RemoveDeadCodeFromSegment(IMLOptimizerRegIOAnalysis& regIoAnalysis, IMLSegment& seg)
{
	// algorithm works like this:
	// Calculate which registers need to be preserved at the end of each segment
	// Then for each segment:
	// - Iterate instructions backwards
	// - Maintain a list of registers which are read at a later point (initially this is the list from the first step)
	// - If an instruction only modifies registers which are not in the read list and has no side effects, then it is dead code and can be replaced with a no-op

	IMLRegisterBits regsNeeded = regIoAnalysis.GetRegistersNeededAtEndOfSegment(seg);

	// start with suffix instruction
	if(seg.HasSuffixInstruction())
	{
		IMLInstruction& imlInstruction = seg.imlList[seg.GetSuffixInstructionIndex()];
		IMLUsedRegisters registersUsed;
		imlInstruction.CheckRegisterUsage(&registersUsed);
		registersUsed.ForEachWrittenGPR([&](IMLReg reg) {
			regsNeeded.erase(reg.GetRegID());
		});
		registersUsed.ForEachReadGPR([&](IMLReg reg) {
			regsNeeded.insert(reg.GetRegID());
		});
	}
	// iterate instructions backwards
	for (sint32 i = seg.imlList.size() - (seg.HasSuffixInstruction() ? 2:1); i >= 0; i--)
	{
		IMLInstruction& imlInstruction = seg.imlList[i];
		IMLUsedRegisters registersUsed;
		imlInstruction.CheckRegisterUsage(&registersUsed);
		// register read -> remove from overwritten list
		// register written -> add to overwritten list

		// check if this instruction only writes registers which will never be read
		bool onlyWritesRedundantRegisters = true;
		registersUsed.ForEachWrittenGPR([&](IMLReg reg) {
			if (regsNeeded.contains(reg.GetRegID()))
				onlyWritesRedundantRegisters = false;
		});
		// check if any of the written registers are read after this point
		registersUsed.ForEachWrittenGPR([&](IMLReg reg) {
			regsNeeded.erase(reg.GetRegID());
		});
		registersUsed.ForEachReadGPR([&](IMLReg reg) {
			regsNeeded.insert(reg.GetRegID());
		});
		if(!imlInstruction.HasSideEffects() && onlyWritesRedundantRegisters)
		{
			imlInstruction.make_no_op();
		}
	}
}

void IMLOptimizerX86_SubstituteCJumpForEflagsJump(IMLOptimizerRegIOAnalysis& regIoAnalysis, IMLSegment& seg)
{
	// convert and optimize bool condition jumps to eflags condition jumps
	// - Moves eflag setter (e.g. cmp) closer to eflags consumer (conditional jump) if necessary. If not possible but required then exit early
	// - Since we only rely on eflags, the boolean register can be optimized out if DCE considers it unused
	// - Further detect and optimize patterns like DEC + CMP + JCC into fused ops (todo)

	// check if this segment ends with a conditional jump
	if(!seg.HasSuffixInstruction())
		return;
	sint32 cjmpInstIndex = seg.GetSuffixInstructionIndex();
	if(cjmpInstIndex < 0)
		return;
	IMLInstruction& cjumpInstr = seg.imlList[cjmpInstIndex];
	if( cjumpInstr.type != IMLType::CONDITIONAL_JUMP )
		return;
	IMLReg regCondBool = cjumpInstr.op_conditional_jump.registerBool;
	bool invertedCondition = !cjumpInstr.op_conditional_jump.mustBeTrue;
	// find the instruction which sets the bool
	sint32 cmpInstrIndex = IMLUtil_FindInstructionWhichWritesRegister(seg, cjmpInstIndex-1, regCondBool, 20);
	if(cmpInstrIndex < 0)
		return;
	// check if its an instruction combo which can be optimized (currently only cmp + cjump) and get the condition
	IMLInstruction& condSetterInstr = seg.imlList[cmpInstrIndex];
	IMLCondition cond;
	if(condSetterInstr.type == IMLType::COMPARE)
		cond = condSetterInstr.op_compare.cond;
	else if(condSetterInstr.type == IMLType::COMPARE_S32)
		cond = condSetterInstr.op_compare_s32.cond;
	else
		return;
	// check if instructions inbetween modify eflags
	sint32 indexEflagsSafeStart = -1; // index of the first instruction which does not modify eflags up to cjump
	for(sint32 i = cjmpInstIndex-1; i > cmpInstrIndex; i--)
	{
		if(IMLOptimizerX86_ModifiesEFlags(seg.imlList[i]))
		{
			indexEflagsSafeStart = i+1;
			break;
		}
	}
	if(indexEflagsSafeStart >= 0)
	{
		cemu_assert(indexEflagsSafeStart > 0);
		// there are eflags-modifying instructions inbetween the bool setter and cjump
		// try to move the eflags setter close enough to the cjump (to indexEflagsSafeStart)
		bool canMove = IMLUtil_CanMoveInstructionTo(seg, cmpInstrIndex, indexEflagsSafeStart);
		if(!canMove)
		{
			return;
		}
		else
		{
			cmpInstrIndex = IMLUtil_MoveInstructionTo(seg, cmpInstrIndex, indexEflagsSafeStart);
		}
	}
	// we can turn the jump into an eflags jump
	cjumpInstr.make_x86_eflags_jcc(cond, invertedCondition);

	// note: x86_eflags_jcc doesn't count towards cond reg reads, so we have to check > 0 here instead of > 1
	if (IMLUtil_CountRegisterReadsInRange(seg, cmpInstrIndex, cjmpInstIndex, regCondBool.GetRegID()) > 0 || regIoAnalysis.IsRegisterNeededAtEndOfSegment(seg, regCondBool.GetRegID()))
		return; // bool register is used beyond the CMP, we can't drop it

	auto& cmpInstr = seg.imlList[cmpInstrIndex];
	cemu_assert_debug(cmpInstr.type == IMLType::COMPARE || cmpInstr.type == IMLType::COMPARE_S32);
	if(cmpInstr.type == IMLType::COMPARE)
	{
		IMLReg regA = cmpInstr.op_compare.regA;
		IMLReg regB = cmpInstr.op_compare.regB;
		seg.imlList[cmpInstrIndex].make_r_r(IMLOperation::OP_X86_CMP, regA, regB);
	}
	else
	{
		IMLReg regA = cmpInstr.op_compare_s32.regA;
		sint32 val = cmpInstr.op_compare_s32.immS32;
		seg.imlList[cmpInstrIndex].make_r_s32(IMLOperation::OP_X86_CMP, regA, val);
	}

}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: an address is made of two halves (lis and addi or ori). Both are known here, so the second instruction can make the whole value,
// and the first is dead code if nothing else reads it
static void IMLOptimizer_ps5FoldConstants(IMLSegment& seg)
{
	boost::container::small_vector<std::pair<IMLRegID, uint32>, 16> constants;
	const auto find = [&](IMLReg reg) { return std::find_if(constants.begin(), constants.end(), [&](const auto& it) { return it.first == reg.GetRegID(); }); };
	for (IMLInstruction& ins : seg.imlList)
	{
		if (ins.type == IMLType::R_R_S32)
		{
			if (const auto it = find(ins.op_r_r_s32.regA); it != constants.end())
			{
				const uint32 imm = (uint32)ins.op_r_r_s32.immS32;
				std::optional<uint32> value;
				if (ins.operation == IMLOperation::OP_ADD)
					value = it->second + imm;
				else if (ins.operation == IMLOperation::OP_SUB)
					value = it->second - imm;
				else if (ins.operation == IMLOperation::OP_AND)
					value = it->second & imm;
				else if (ins.operation == IMLOperation::OP_OR)
					value = it->second | imm;
				else if (ins.operation == IMLOperation::OP_XOR)
					value = it->second ^ imm;
				if (value)
				{
					const IMLReg result = ins.op_r_r_s32.regR;
					ins.make_r_s32(IMLOperation::OP_ASSIGN, result, (sint32)*value);
				}
			}
		}
		IMLUsedRegisters usage;
		ins.CheckRegisterUsage(&usage);
		usage.ForEachWrittenGPR([&](IMLReg reg) {
			if (const auto it = find(reg); it != constants.end())
				constants.erase(it);
		});
		if (ins.type == IMLType::R_S32 && ins.operation == IMLOperation::OP_ASSIGN && ins.op_r_immS32.regR.GetRegFormat() == IMLRegFormat::I32)
			constants.emplace_back(ins.op_r_immS32.regR.GetRegID(), (uint32)ins.op_r_immS32.immS32);
	}
}
#endif

void IMLOptimizer_StandardOptimizationPassForSegment(IMLOptimizerRegIOAnalysis& regIoAnalysis, IMLSegment& seg)
{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	IMLOptimizer_ps5FoldConstants(seg);
#endif
	IMLOptimizer_RemoveDeadCodeFromSegment(regIoAnalysis, seg);

#ifdef ARCH_X86_64
	// x86 specific optimizations
	IMLOptimizerX86_SubstituteCJumpForEflagsJump(regIoAnalysis, seg); // this pass should be applied late since it creates invisible eflags dependencies (which would break further register dependency analysis)
#endif
}

void IMLOptimizer_StandardOptimizationPass(ppcImlGenContext_t& ppcImlGenContext)
{
	IMLOptimizerRegIOAnalysis regIoAnalysis(ppcImlGenContext.segmentList2, ppcImlGenContext.GetMaxRegId());
	regIoAnalysis.ComputeDepedencies();
	for (IMLSegment* segIt : ppcImlGenContext.segmentList2)
	{
		IMLOptimizer_StandardOptimizationPassForSegment(regIoAnalysis, *segIt);
	}
}

using IMLSinglePrecisionRegisters = boost::dynamic_bitset<uint64>;

static bool IMLIsSinglePrecisionRegister(const IMLSinglePrecisionRegisters& singlePrecisionRegisters, IMLReg reg)
{
	return reg.GetBaseFormat() == IMLRegFormat::F64 && singlePrecisionRegisters.test(reg.GetRegID());
}

static void IMLUpdateSinglePrecisionRegisters(const IMLInstruction& inst, IMLSinglePrecisionRegisters& singlePrecisionRegisters)
{
	// calls and macros can change registers without reporting them
	if (inst.type == IMLType::CALL_IMM ||
		(inst.type == IMLType::MACRO && inst.operation != IMLOperation::MACRO_COUNT_CYCLES))
	{
		singlePrecisionRegisters.reset();
		return;
	}

	IMLReg result = IMLREG_INVALID;
	bool knownSingle = false;
	if (inst.type == IMLType::FPR_R)
	{
		result = inst.op_fpr_r.regR;
		switch (inst.operation)
		{
		case IMLOperation::OP_FPR_ROUND_TO_SINGLE_PRECISION_BOTTOM:
		case IMLOperation::OP_FPR_LOAD_ONE:
			knownSingle = true;
			break;
		case IMLOperation::OP_FPR_NEGATE:
		case IMLOperation::OP_FPR_ABS:
		case IMLOperation::OP_FPR_NEGATIVE_ABS:
			knownSingle = IMLIsSinglePrecisionRegister(singlePrecisionRegisters, result);
			break;
		}
	}
	else if (inst.type == IMLType::FPR_R_R && inst.operation == IMLOperation::OP_FPR_ASSIGN)
	{
		result = inst.op_fpr_r_r.regR;
		knownSingle = IMLIsSinglePrecisionRegister(singlePrecisionRegisters, inst.op_fpr_r_r.regA);
	}
	else if (inst.type == IMLType::FPR_R_R_R_R && inst.operation == IMLOperation::OP_FPR_SELECT)
	{
		result = inst.op_fpr_r_r_r_r.regR;
		knownSingle = IMLIsSinglePrecisionRegister(singlePrecisionRegisters, inst.op_fpr_r_r_r_r.regB) &&
			IMLIsSinglePrecisionRegister(singlePrecisionRegisters, inst.op_fpr_r_r_r_r.regC);
	}

	// check sources before clearing destinations, since they may alias
	IMLUsedRegisters usage;
	inst.CheckRegisterUsage(&usage);
	usage.ForEachWrittenGPR([&](IMLReg reg) { singlePrecisionRegisters.reset(reg.GetRegID()); });
	if (knownSingle)
		singlePrecisionRegisters.set(result.GetRegID());
}

void IMLOptimizer_OptimizeSinglePrecisionStores(ppcImlGenContext_t& ppcImlGenContext)
{
	// use single-precision conversion for stfs values already rounded to single precision
	// only track the lower F64 lane; lfs may load denormals and NaNs
	auto& segments = ppcImlGenContext.segmentList2;
	bool hasStore = false;
	bool hasProducer = false;
	for (size_t i = 0; i < segments.size(); i++)
	{
		segments[i]->momentaryIndex = static_cast<sint32>(i);
		for (auto& inst : segments[i]->imlList)
		{
			if (inst.type == IMLType::FPR_STORE || inst.type == IMLType::FPR_STORE_INDEXED)
				hasStore |= inst.op_storeLoad.mode == PPCREC_FPR_ST_MODE_SINGLE && !inst.op_storeLoad.flags2.notExpanded;
			hasProducer |= inst.type == IMLType::FPR_R &&
				(inst.operation == IMLOperation::OP_FPR_ROUND_TO_SINGLE_PRECISION_BOTTOM || inst.operation == IMLOperation::OP_FPR_LOAD_ONE);
		}
	}
	if (!hasStore || !hasProducer)
		return;

	// follow executable branches, ignoring register liveness hints
	std::vector<bool> reachable(segments.size(), false);
	std::vector<size_t> workList;
	auto enqueueReachable = [&](IMLSegment* seg)
	{
		if (seg && !reachable[seg->momentaryIndex])
		{
			reachable[seg->momentaryIndex] = true;
			workList.push_back(seg->momentaryIndex);
		}
	};
	for (auto* seg : segments)
	{
		if (seg->isEnterable || seg->list_prevSegments.empty())
			enqueueReachable(seg);
	}
	for (size_t i = 0; i < workList.size(); i++)
	{
		auto* seg = segments[workList[i]];
		enqueueReachable(seg->nextSegmentBranchNotTaken);
		enqueueReachable(seg->nextSegmentBranchTaken);
	}

	// intersect incoming values to keep only known single-precision registers
	const size_t regCount = static_cast<size_t>(ppcImlGenContext.GetMaxRegId()) + 1;
	std::vector<IMLSinglePrecisionRegisters> outputs(segments.size(), IMLSinglePrecisionRegisters(regCount));
	for (size_t i : workList)
		outputs[i].set();
	IMLSinglePrecisionRegisters singlePrecisionRegisters(regCount);
	auto readInput = [&](IMLSegment* seg)
	{
		if (seg->isEnterable || seg->list_prevSegments.empty())
			singlePrecisionRegisters.reset();
		else
		{
			singlePrecisionRegisters.set();
			for (auto* prev : seg->list_prevSegments)
				singlePrecisionRegisters &= outputs[prev->momentaryIndex];
		}
	};
	std::vector<bool> queued = reachable;
	std::queue<size_t> pending;
	for (size_t index : workList)
		pending.push(index);
	while (!pending.empty())
	{
		const size_t index = pending.front();
		pending.pop();
		queued[index] = false;
		auto* seg = segments[index];
		readInput(seg);
		for (const auto& inst : seg->imlList)
			IMLUpdateSinglePrecisionRegisters(inst, singlePrecisionRegisters);
		if (seg->nextSegmentIsUncertain)
			singlePrecisionRegisters.reset();
		if (singlePrecisionRegisters == outputs[index])
			continue;
		outputs[index] = singlePrecisionRegisters;
		for (auto* next : {seg->nextSegmentBranchNotTaken, seg->nextSegmentBranchTaken})
		{
			if (next && !queued[next->momentaryIndex])
			{
				queued[next->momentaryIndex] = true;
				pending.push(next->momentaryIndex);
			}
		}
	}

	// lower stores after all incoming paths have been processed
	for (auto* seg : segments)
	{
		if (!reachable[seg->momentaryIndex])
			continue;
		readInput(seg);
		for (auto& inst : seg->imlList)
		{
			if ((inst.type == IMLType::FPR_STORE || inst.type == IMLType::FPR_STORE_INDEXED) &&
				inst.op_storeLoad.mode == PPCREC_FPR_ST_MODE_SINGLE && !inst.op_storeLoad.flags2.notExpanded &&
				IMLIsSinglePrecisionRegister(singlePrecisionRegisters, inst.op_storeLoad.registerData))
				inst.op_storeLoad.mode = PPCREC_FPR_ST_MODE_SINGLE_FTZ;
			IMLUpdateSinglePrecisionRegisters(inst, singlePrecisionRegisters);
		}
	}
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: what only shows once each value has its register of the CPU and the loads and stores of the guest's registers are in place

static uint64 IMLPs5RegisterBit(IMLReg reg)
{
	cemu_assert_debug(reg.GetRegID() < 64);
	return 1ull << reg.GetRegID();
}

static std::pair<uint64, uint64> IMLPs5ReadAndWritten(const IMLInstruction& ins)
{
	std::pair<uint64, uint64> bits{};
	IMLUsedRegisters usage;
	ins.CheckRegisterUsage(&usage);
	usage.ForEachAccessedGPR([&](IMLReg reg, bool isWritten) { (isWritten ? bits.second : bits.first) |= IMLPs5RegisterBit(reg); });
	return bits;
}

static bool IMLPs5IsCopy(const IMLInstruction& ins)
{
	return (ins.type == IMLType::R_R && ins.operation == IMLOperation::OP_ASSIGN && ins.op_r_r.regR.GetRegFormat() == IMLRegFormat::I32 && ins.op_r_r.regA.GetRegFormat() == IMLRegFormat::I32) ||
		(ins.type == IMLType::FPR_R_R && ins.operation == IMLOperation::OP_FPR_ASSIGN);
}

// its code changes no register of the CPU but the ones it reports
static bool IMLPs5IsPlain(const IMLInstruction& ins)
{
	switch (ins.type)
	{
	case IMLType::NO_OP:
	case IMLType::R_NAME:
	case IMLType::NAME_R:
	case IMLType::COMPARE:
	case IMLType::COMPARE_S32:
	case IMLType::LOAD:
	case IMLType::STORE:
	case IMLType::FPR_LOAD:
	case IMLType::FPR_STORE:
	case IMLType::FPR_R_R_R:
	case IMLType::FPR_COMPARE:
		return true;
	case IMLType::FPR_R_R:
	case IMLType::R_S32:
	case IMLType::R_R:
		return ins.operation != IMLOperation::OP_X86_CMP;
	case IMLType::R_R_S32:
	case IMLType::R_R_R:
		return ins.operation == IMLOperation::OP_ADD || ins.operation == IMLOperation::OP_SUB || ins.operation == IMLOperation::OP_AND ||
			ins.operation == IMLOperation::OP_OR || ins.operation == IMLOperation::OP_XOR;
	case IMLType::MACRO:
		return ins.operation == IMLOperation::MACRO_COUNT_CYCLES;
	default:
		return false;
	}
}

// the register that gets the result, of an instruction that can as well put it in another one
static IMLReg* IMLPs5MovableResult(IMLInstruction& ins)
{
	switch (ins.type)
	{
	case IMLType::R_NAME:
		return &ins.op_r_name.regR;
	case IMLType::LOAD:
	case IMLType::FPR_LOAD:
		return &ins.op_storeLoad.registerData;
	case IMLType::R_S32:
		return ins.operation == IMLOperation::OP_ASSIGN ? &ins.op_r_immS32.regR : nullptr;
	case IMLType::R_R_S32:
		return &ins.op_r_r_s32.regR;
	case IMLType::R_R:
		return ins.operation == IMLOperation::OP_ASSIGN ? &ins.op_r_r.regR : nullptr;
	case IMLType::FPR_R_R:
		return ins.operation == IMLOperation::OP_FPR_ASSIGN ? &ins.op_fpr_r_r.regR : nullptr;
	default:
		return nullptr;
	}
}

static void IMLPs5RemoveCopies(IMLSegment& seg)
{
	auto& list = seg.imlList;
	const sint32 count = (sint32)list.size();
	// what is read later, behind each instruction
	IMLVector<uint64> liveBehind(count);
	const auto updateLive = [&](sint32 from, sint32 to) {
		for (sint32 i = from; i >= to; i--)
		{
			liveBehind[i] = seg.ps5LiveRegisters;
			if (i + 1 < count)
			{
				const auto [read, written] = IMLPs5ReadAndWritten(list[i + 1]);
				liveBehind[i] = (liveBehind[i + 1] & ~written) | read;
			}
		}
	};
	updateLive(count - 1, 0);
	for (sint32 i = 0; i < count; i++)
	{
		if (!IMLPs5IsCopy(list[i]))
			continue;
		const IMLReg target = list[i].type == IMLType::R_R ? list[i].op_r_r.regR : list[i].op_fpr_r_r.regR;
		const IMLReg source = list[i].type == IMLType::R_R ? list[i].op_r_r.regA : list[i].op_fpr_r_r.regA;
		const uint64 targetBit = IMLPs5RegisterBit(target);
		const uint64 sourceBit = IMLPs5RegisterBit(source);
		if (targetBit == sourceBit)
		{
			list[i].make_no_op();
			continue;
		}
		// the source is not needed any more: what made it can put it in the target at once
		if (!(liveBehind[i] & sourceBit))
		{
			sint32 origin = i - 1;
			for (; origin >= 0 && i - origin < 12; origin--)
			{
				const auto [read, written] = IMLPs5ReadAndWritten(list[origin]);
				if (written & sourceBit)
					break;
				if (!IMLPs5IsPlain(list[origin]) || ((read | written) & (targetBit | sourceBit)))
				{
					origin = -1;
					break;
				}
			}
			if (origin >= 0 && i - origin < 12)
			{
				if (IMLReg* const result = IMLPs5MovableResult(list[origin]); result && !(liveBehind[origin] & targetBit))
				{
					result->SetRegID(target.GetRegID());
					list[i].make_no_op();
					updateLive(i, origin);
					continue;
				}
			}
		}
		// what stores the target can store the source, as long as that keeps its value. Without a reader the copy is not needed
		sint32 last = i;
		bool isNeeded = true;
		for (sint32 k = i + 1; k < count; k++)
		{
			const auto [read, written] = IMLPs5ReadAndWritten(list[k]);
			if (read & targetBit)
			{
				if (list[k].type != IMLType::NAME_R)
					break;
				last = k;
			}
			if (!(liveBehind[k] & targetBit) || (written & targetBit))
			{
				isNeeded = false;
				break;
			}
			if (!IMLPs5IsPlain(list[k]) || (written & sourceBit))
				break;
		}
		if (isNeeded)
			continue;
		for (sint32 k = i + 1; k <= last; k++)
		{
			if (list[k].type == IMLType::NAME_R && IMLPs5RegisterBit(list[k].op_r_name.regR) == targetBit)
				list[k].op_r_name.regR.SetRegID(source.GetRegID());
		}
		list[i].make_no_op();
		updateLive(last, i > 0 ? i - 1 : 0);
	}
}

void IMLOptimizer_ps5AfterRegisterAllocation(ppcImlGenContext_t& ppcImlGenContext)
{
	const auto& segments = ppcImlGenContext.segmentList2;
	// The temporaries are for the inside of one instruction of the game: nobody else looks at them. The register allocator treats them like
	// the guest's registers and stores them
	const auto isTemporary = [](IMLName name) {
		return (name >= PPCREC_NAME_TEMPORARY && name < PPCREC_NAME_TEMPORARY + 4) || (name >= PPCREC_NAME_TEMPORARY_FPR0 && name < PPCREC_NAME_TEMPORARY_FPR0 + 8);
	};
	boost::container::small_vector<IMLName, 8> loadedTemporaries;
	for (const IMLSegment* seg : segments)
		for (const IMLInstruction& ins : seg->imlList)
			if (ins.type == IMLType::R_NAME && isTemporary(ins.op_r_name.name))
				loadedTemporaries.push_back(ins.op_r_name.name);
	for (IMLSegment* seg : segments)
		for (IMLInstruction& ins : seg->imlList)
			if (ins.type == IMLType::NAME_R && isTemporary(ins.op_r_name.name) && std::find(loadedTemporaries.begin(), loadedTemporaries.end(), ins.op_r_name.name) == loadedTemporaries.end())
				ins.make_no_op();

	// which registers of the CPU each segment hands on. All of the guest's state is in memory where the function is left
	ppcImlGenContext.UpdateSegmentIndices();
	IMLVector<std::pair<uint64, uint64>> usage(segments.size()); // read before they are written, and written
	const auto updateUsage = [&](size_t index) {
		uint64 needed = 0;
		uint64 allWritten = 0;
		const auto& list = segments[index]->imlList;
		for (size_t i = list.size(); i-- > 0;)
		{
			const auto [read, written] = IMLPs5ReadAndWritten(list[i]);
			needed = (needed & ~written) | read;
			allWritten |= written;
		}
		usage[index] = {needed, allWritten};
	};
	for (size_t i = 0; i < segments.size(); i++)
	{
		updateUsage(i);
		segments[i]->ps5LiveRegisters = 0;
	}
	const auto neededBy = [&](const IMLSegment* seg) { return seg ? usage[seg->momentaryIndex].first | (seg->ps5LiveRegisters & ~usage[seg->momentaryIndex].second) : 0ull; };
	for (bool isChanged = true; isChanged;)
	{
		isChanged = false;
		for (size_t i = segments.size(); i-- > 0;)
		{
			const uint64 live = neededBy(segments[i]->nextSegmentBranchTaken) | neededBy(segments[i]->nextSegmentBranchNotTaken);
			isChanged |= live != segments[i]->ps5LiveRegisters;
			segments[i]->ps5LiveRegisters = live;
		}
	}
	for (IMLSegment* seg : segments)
	{
		if (seg->imlList.empty())
			continue;
		IMLPs5RemoveCopies(*seg);
		// values nothing reads any more. A compare stays: the jump behind it may need its flags
		uint64 live = seg->ps5LiveRegisters;
		for (size_t i = seg->imlList.size(); i-- > 0;)
		{
			IMLInstruction& ins = seg->imlList[i];
			const auto [read, written] = IMLPs5ReadAndWritten(ins);
			if (!(live & written) && (IMLPs5IsCopy(ins) || ins.type == IMLType::R_NAME || (ins.type == IMLType::R_S32 && ins.operation == IMLOperation::OP_ASSIGN)))
			{
				ins.make_no_op();
				continue;
			}
			live = (live & ~written) | read;
		}
		std::erase_if(seg->imlList, [](const IMLInstruction& ins) { return ins.type == IMLType::NO_OP; });
	}
}
#endif
