// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - network.cfg written and read back (the shares model, ps5_shares.cpp), and the share
// problem classifier (ps5_share_problem.h). Built with PS5_SHARES_HOST_TEST, so it needs no layer.
// Run by ps5/tests/run-host-tests.sh.
#include "ps5_shares.h"
#include "ps5_share_problem.h"

#include "../host_check.h"

#include <cstdio>
#include <sys/stat.h>
#include <string>

using namespace PS5Shares;
using PS5SharesProblem::Problem;

int main(int argc, char** argv)
{
	const std::string dir = argc > 1 ? argv[1] : "/tmp";
	const std::string path = dir + "/cemu-ps5-network.cfg";

	ShareFile out;
	out.user = "player";
	out.password = "secret pass";
	out.uid = "1000";
	out.gid = "1000";
	// an SMB share using the file's account
	out.shares.push_back(Share{"games", false, "192.168.1.10", "Games/WiiU", "", "", ""});
	// an SMB share with its own account and a password with characters that must be encoded
	out.shares.push_back(Share{"nas", false, "nas.local", "share/folder", "WORK;bob", "p@ss/word", ""});
	// an NFS export
	out.shares.push_back(Share{"vol1", true, "192.168.1.20", "/volume1/games", "", "", ""});

	std::string error;
	const mode_t oldMask = umask(022); // a usual umask: the file must still be the title's only
	CHECK(writeShares(path, out, &error), "network.cfg is written (%s)", error.c_str());
	umask(oldMask);
	{
		struct stat st{};
		CHECK(stat(path.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600, "network.cfg is mode 0600 (it holds passwords): %o",
			  (unsigned)(st.st_mode & 0777));
	}

	ShareFile in;
	CHECK(readShares(path, in, &error), "network.cfg is read back (%s)", error.c_str());
	CHECK(in.user == "player" && in.password == "secret pass", "the file's account round-trips");
	CHECK(in.uid == "1000" && in.gid == "1000", "the file's uid/gid round-trip");
	CHECK(in.shares.size() == 3, "all three shares round-trip (got %zu)", in.shares.size());
	if (in.shares.size() == 3)
	{
		CHECK(in.shares[0].name == "games" && !in.shares[0].nfs && in.shares[0].host == "192.168.1.10" &&
			in.shares[0].path == "Games/WiiU" && in.shares[0].user.empty(), "the plain SMB share round-trips");
		CHECK(in.shares[1].name == "nas" && in.shares[1].user == "WORK;bob" && in.shares[1].password == "p@ss/word",
			"the SMB share's own account (with ';' and special characters) round-trips: user=%s password=%s",
			in.shares[1].user.c_str(), in.shares[1].password.c_str());
		CHECK(in.shares[2].nfs && in.shares[2].host == "192.168.1.20" && in.shares[2].path == "/volume1/games",
			"the NFS export round-trips: host=%s path=%s", in.shares[2].host.c_str(), in.shares[2].path.c_str());
	}
	std::remove(path.c_str());

	// the classifier: the server's or library's words to a kind
	CHECK(PS5SharesProblem::Classify("STATUS_LOGON_FAILURE") == Problem::SignIn, "a logon failure is SignIn");
	CHECK(PS5SharesProblem::Classify("STATUS_BAD_NETWORK_NAME") == Problem::NoSuchShare, "a bad share name is NoSuchShare");
	CHECK(PS5SharesProblem::Classify("STATUS_ACCESS_DENIED") == Problem::Denied, "access denied is Denied");
	CHECK(PS5SharesProblem::Classify("Connection refused") == Problem::Refused, "connection refused is Refused");
	CHECK(PS5SharesProblem::Classify("connect() timed out") == Problem::Unreachable, "a timeout is Unreachable");
	CHECK(PS5SharesProblem::Classify("no address for nas.local, could not resolve") == Problem::UnknownName,
		"a name that will not resolve is UnknownName");
	CHECK(PS5SharesProblem::Classify("NFS: No such file or directory") == Problem::NoFolder, "a missing folder is NoFolder");
	CHECK(PS5SharesProblem::Classify("something odd") == Problem::Other, "an unknown message is Other");
	CHECK(std::string(PS5SharesProblem::Text(Problem::None)).find("Cemu") != std::string::npos,
		"the success text names Cemu, not Crux2");

	// shareMountName: a safe, unique mount name
	{
		std::vector<std::string> taken = {"/smb/games"};
		const std::string name = shareMountName("My Games!", taken);
		CHECK(name.find(' ') == std::string::npos && name.find('!') == std::string::npos,
			"the mount name drops spaces and punctuation: %s", name.c_str());
		CHECK(name.size() <= 28 && !name.empty(), "the mount name is within length");
	}

	std::printf("shares: %u checks, %u failed\n", g_checks, g_failed);
	return g_failed ? 1 : 0;
}
