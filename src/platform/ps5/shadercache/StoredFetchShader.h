#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - whether Cemu can read a fetch shader that a shader cache file holds. Cemu's own parser
// (LatteShaderRecompiler_createFetchShader, FetchShader.cpp) stops the emulator on what it doesn't know. That is right
// for a game's shader, and wrong for one out of a file, which another Cemu may have written: there the entry can simply be
// left out, and the game's own shader is translated when it comes. So a stored one is read here first, the way the
// parser goes through it, and only what would stop the parser is looked for.

#include "Cafe/HW/Latte/Core/FetchShader.h"
#include "Cafe/HW/Latte/ISA/LatteInstructions.h"

#include <array>
#include <cstring>
#include <span>

uint32 LatteShaderRecompiler_getAttributeSize(Latte::E_HWFMT format); // FetchShader.cpp

namespace ps5::shadercache
{
	class StoredFetchShader
	{
	public:
		explicit StoredFetchShader(std::span<uint8> program) : m_program(program) {}

		bool CemuCanRead()
		{
			if (m_program.empty())
				return true; // some games have such a one
			if (m_program.size() < sizeof(LatteCFInstruction))
				return false;
			return StartsWithControlFlow() ? ControlFlow() : Fetches();
		}

	private:
		uint32 Word(size_t index) const
		{
			uint32 word;
			std::memcpy(&word, m_program.data() + index * sizeof(word), sizeof(word));
			return word;
		}

		// As createFetchShader tells a whole program from the fetch instructions alone, which older caches have.
		bool StartsWithControlFlow() const
		{
			constexpr uint32 kCount = 3u << 10 | 1u << 19;
			return Word(0) % 2 == 0 && Word(0) <= 0x30 && (Word(1) & ~kCount) == 0x01800000;
		}

		bool ControlFlow()
		{
			const auto* step = reinterpret_cast<const LatteCFInstruction*>(m_program.data());
			for (size_t left = m_program.size() / sizeof(*step); left != 0 && step->getField_Opcode() != LatteCFInstruction::INST_RETURN; --left, ++step)
			{
				if (step->getField_Opcode() == LatteCFInstruction::INST_VTX_TC)
				{
					const auto* clause = step->getParserIfOpcodeMatch<LatteCFInstruction_DEFAULT>();
					const size_t start = clause->getField_ADDR(), size = clause->getField_COUNT() * sizeof(LatteClauseInstruction_VTX);
					if (start > m_program.size() || size > m_program.size() - start)
						return false;
					const auto* fetch = reinterpret_cast<const LatteClauseInstruction_VTX*>(m_program.data() + start);
					for (size_t i = 0; i < clause->getField_COUNT(); ++i)
						if (fetch[i].getField_VTX_INST() != LatteClauseInstruction_VTX::VTX_INST::_VTX_INST_SEMANTIC || !Fetch(fetch[i]))
							return false;
				}
				if (step->getField_END_OF_PROGRAM())
					break;
			}
			return true;
		}

		bool Fetches()
		{
			const size_t words = m_program.size() / sizeof(uint32);
			constexpr size_t kLength = sizeof(LatteClauseInstruction_VTX) / sizeof(uint32);
			for (size_t at = 0; at < words;)
			{
				const auto kind = static_cast<LatteClauseInstruction_VTX::VTX_INST>(Word(at) & 0x1F);
				if (kind == LatteClauseInstruction_VTX::VTX_INST::_VTX_INST_SEMANTIC)
				{
					if (words - at < kLength || !Fetch(*reinterpret_cast<const LatteClauseInstruction_VTX*>(m_program.data() + at * sizeof(uint32))))
						return false;
				}
				else if (kind != LatteClauseInstruction_VTX::VTX_INST::_VTX_INST_MEM)
				{
					++at; // passed over word by word
					continue;
				}
				at += kLength;
			}
			return true;
		}

		// One attribute. The parser wants a format it has a size for, and at most 127 of one vertex buffer.
		bool Fetch(const LatteClauseInstruction_VTX& fetch)
		{
			constexpr uint8 kMostOfABuffer = 127;
			return LatteShaderRecompiler_getAttributeSize(fetch.getField_DATA_FORMAT()) != 0 && m_ofBuffer[fetch.getField_BUFFER_ID() & 0xFF]++ < kMostOfABuffer;
		}

		std::span<uint8> m_program;
		std::array<uint8, 256> m_ofBuffer{}; // attributes counted, by the buffer's number
	};
}
