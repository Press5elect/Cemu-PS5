// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a Bluetooth host that knows one kind of device, the Wii Remote.
//
// It is only the protocol: bytes of the controller go in (Event, Data), bytes for it come out (Next), and the time is
// handed to it. No thread, no USB, no file. Written from the Bluetooth Core Specification (HCI, L2CAP), the HID
// profile's two channels and WiiBrew's "Wiimote" (discovery, the PINs, the order of things).
//
// Pairing: the Remotes that answer an inquiry have their class and name checked, and are called. The PIN of one whose
// SYNC button was pressed is this controller's address, and it is bonded: it calls back with any button from then on.
// The PIN of one with 1 and 2 pressed is its own address, and it stays for this time only. Which one it is cannot be
// seen from here, so the first PIN is tried first; an old Remote that takes neither is connected without.
//
// An adapter with a Realtek chip gets its firmware first (Realtek.h): the host says WantsFirmware, and goes on after Load.
//
// Two kinds of controller:
//   - Own: an adapter that is nobody else's. It is reset, and listens for calls.
//   - Shared: the console's chip, which the system uses for the DualSense at the same time. It is never reset or set
//     up, only what these Remotes need is asked of it, and any packet can be missing, because the system's driver took it.
//     So nothing here waits for a packet without an end, and what is not known to be about a Remote of ours is counted
//     and left alone. A link that was silent for a moment is not touched any more: its number may be another's by now.
#pragma once

#include "Realtek.h"

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace ps5::bluetooth
{
	using Address = std::array<uint8_t, 6>; // as HCI sends it: the last byte of the written address first
	std::string Text(const Address& address);

	struct Bond
	{
		Address remote{};
		Address host{}; // a key is good for one controller only
		std::array<uint8_t, 16> key{};
		int place = 0;
		bool operator==(const Bond&) const = default;
	};

	class RemoteHost
	{
	public:
		static constexpr int kPlaces = 4;
		enum class Kind : uint8_t { Own, Shared };
		enum class State : uint8_t
		{
			Starting,
			Ready,
			WantsFirmware, // Chip() says which: Load it
			Loading,
			NeedsFirmware, // of a kind that is not known here
			Silent,		   // no answer, or the firmware was not taken
			Closed,
		};
		// What the search came to; it stays until the next search.
		enum class Progress : uint8_t { None, Searching, Connecting, Connected, NotFound, Refused, Full };

		struct Packet
		{
			bool command = false; // else ACL data
			std::vector<uint8_t> bytes;
		};
		struct Hooks
		{
			std::function<void(int place)> came;
			std::function<void(int place, const char* why)> left;
			std::function<void(int place, const uint8_t* report, size_t length)> report; // its id first
			std::function<void(const std::vector<Bond>&)> bonds;						 // they changed: to be saved
			std::function<void(const std::string&)> log;
		};
		struct Counts
		{
			unsigned foreignEvents = 0, foreignCalls = 0, foreignData = 0, broken = 0, lost = 0;
		};

		RemoteHost(Kind kind, std::vector<Bond> bonds, Hooks hooks, int64_t now);

		void Event(const uint8_t* data, size_t length, int64_t now);
		void Data(const uint8_t* data, size_t length, int64_t now);
		void Tick(int64_t now);
		bool Next(Packet& packet); // in order; Tick before it

		void Load(const std::vector<uint8_t>& firmware, const std::vector<uint8_t>& configuration, int64_t now);
		void Search(bool on, int64_t now); // a minute
		bool Send(int place, const uint8_t* report, size_t length);
		void Forget(int place);
		void Close(int64_t now); // ends the search and the links; Now() is Closed when that is done, in half a second at most

		State Now() const { return m_state; }
		const realtek::Chip* Chip() const { return m_chip; }
		Progress SearchState() const { return m_progress; }
		int SearchPlace() const { return m_progressPlace; }
		int SearchLeft(int64_t now) const { return m_searching && m_searchEnd > now ? static_cast<int>((m_searchEnd - now + 999) / 1000) : 0; }
		const std::vector<Bond>& Bonds() const { return m_bonds; }
		bool Connected(int place) const;
		bool AnyLink() const { return !m_links.empty(); }
		bool Handshaking() const;		 // a link that is not up yet, or a search: every event counts
		uint16_t Manufacturer() const { return m_manufacturer; }
		const Address& Host() const { return m_host; }
		const Counts& Counted() const { return m_counts; }

	private:
		enum class Pin : uint8_t { Host, Remote, None };
		struct Channel
		{
			uint16_t local = 0, remote = 0; // 0: not yet
			bool asked = false;				// by us
			bool ours = false, theirs = false; // each side's configuration was accepted
			bool Open() const { return remote && ours && theirs; }
		};
		enum class Step : uint8_t { Calling, Answering, Proving, Opening, Up, Ending };
		struct Link
		{
			Address address{};
			uint16_t handle = 0xFFFF;
			Step step = Step::Calling;
			bool incoming = false;
			int place = -1;
			Pin pin = Pin::Host;
			bool keySent = false, pinSent = false;
			int nudges = 0;
			std::optional<std::array<uint8_t, 16>> key;
			Channel control, interrupt;
			uint16_t older = 0;	 // the interrupt channel's number here before it was opened anew: reports may still come on it
			int64_t asked = 0, answered = 0; // the first report to it, and its first one
			int64_t since = 0;	// the step's begin
			int64_t acted = 0;	// the last thing done for it
			int64_t heard = 0;	// the last sign that the handle is still its
			std::vector<uint8_t> part; // an L2CAP packet that has not come whole
			std::deque<std::vector<uint8_t>> out;
			int flying = 0;
			int64_t flew = 0;
			unsigned sent = 0, arrived = 0, stuck = 0, reports = 0; // data packets, those it confirmed, how often none was; its reports
			int64_t counted = 0;
			int counts = 0;
			uint8_t signal = 1;
			int64_t began = 0;	// when it was connected
			std::string steps;	// what happened since, for the log
		};
		struct Seen // a device that answered the search
		{
			Address address{};
			uint32_t cls = 0;
			uint8_t scan = 0;
			uint16_t clock = 0;
			int64_t at = 0;
			enum class Name : uint8_t { Unknown, Asked, Wii, Other } name = Name::Unknown;
			int nameTries = 0, calls = 0;
			int64_t next = 0; // not before
			Pin pin = Pin::Host;
		};
		struct Command
		{
			uint16_t code;
			std::vector<uint8_t> parameters;
		};

		void Say(const char* format, ...) __attribute__((format(printf, 2, 3)));
		void Note(Link& link, const char* format, ...) __attribute__((format(printf, 3, 4)));
		void SaySteps(Link& link);
		void SayCounts(Link& link);
		void Do(uint16_t code, std::vector<uint8_t> parameters = {});
		void Done(uint16_t code, uint8_t status, const uint8_t* data, size_t length, int64_t now);
		void Start(int64_t now);
		void Ask();
		bool Firmware(); // whether the start waits for one
		void NotTaken(const std::string& why);
		void LoadPiece();
		void Found(const uint8_t* address, uint32_t cls, uint8_t scan, uint16_t clock, int64_t now);
		void Names(const uint8_t* address, uint8_t status, const char* name, size_t length, int64_t now);
		void SearchStep(int64_t now);
		void StopInquiry();
		void Call(Seen& seen, int64_t now);
		void CallFailed(Link& link, uint8_t status, int64_t now);
		void Prove(Link& link, int64_t now);
		void Proved(Link& link, uint8_t status, int64_t now);
		void ReplyKey(Link& link);
		void ReplyPin(Link& link);
		void LinkStep(Link& link, int64_t now);
		void OpenChannels(Link& link, int64_t now);
		void MaybeUp(Link& link, int64_t now);
		void Hang(Link& link, int64_t now, const char* why); // ends a link that is surely ours
		void Remove(Link& link, const char* why);
		void Signal(Link& link, uint8_t code, uint8_t id, const std::vector<uint8_t>& data);
		void Signals(Link& link, const uint8_t* data, size_t length, int64_t now);
		void Frame(Link& link, uint16_t channel, const uint8_t* data, size_t length, int64_t now);
		void Queue(Link& link, uint16_t channel, const uint8_t* data, size_t length);
		void Keep(Link& link);
		int FreePlace(const Address& address) const;
		Link* ByHandle(uint16_t handle);
		Link* ByAddress(const uint8_t* address);
		Bond* BondOf(const Address& address);
		Seen* SeenOf(const Address& address);
		bool Sure(const Link& link, int64_t now) const;

		const Kind m_kind;
		Hooks m_hooks;
		std::vector<Bond> m_bonds;
		State m_state = State::Starting;
		int64_t m_now = 0;
		Address m_host{};
		uint16_t m_manufacturer = 0xFFFF;
		int m_buffers = 2;

		std::deque<Command> m_commands;
		uint16_t m_running = 0; // the command whose answer is waited for
		int64_t m_ranAt = 0;
		bool m_resetAgain = false;
		bool m_dropped = false; // a firmware from an earlier start was thrown out
		int64_t m_askAt = 0;	// when the chip is asked anew after that
		bool m_closeReset = false;
		int m_told = 0; // events of no known kind that are in the log
		int m_silent = 0; // commands without an answer in a row
		int m_startStep = 0;

		// what the adapter's version says, and the firmware on its way into it
		uint8_t m_hci = 0, m_cut = 0;
		uint16_t m_revision = 0, m_subversion = 0;
		const realtek::Chip* m_chip = nullptr;
		std::vector<uint8_t> m_program;
		size_t m_piece = 0;
		bool m_lastPiece = false, m_loaded = false;
		int64_t m_loadedAt = 0;

		std::deque<Link> m_links; // references stay good while others are added
		std::vector<Seen> m_seen;
		std::deque<std::vector<uint8_t>> m_early; // data of a link whose news has not come yet
		bool m_searching = false;
		int64_t m_searchEnd = 0, m_inquiryAt = 0, m_nextInquiry = 0;
		bool m_inquiry = false, m_limited = false;
		Progress m_progress = Progress::None;
		int m_progressPlace = -1;
		uint16_t m_nextChannel = 0x0040;
		int64_t m_closing = 0;
		Counts m_counts;
	};
}
