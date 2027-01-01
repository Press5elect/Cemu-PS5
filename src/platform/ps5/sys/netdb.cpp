// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - name lookups (getaddrinfo, freeaddrinfo, getnameinfo) for the whole title.
//
// Crux2's ps5/frontend/ps5_libc.c (Press5elect, "Crux2 by Press5elect"), with Cemu-PS5's log. The
// platform layer's ps5_getaddrinfo, which PS5_Vulkan's link recipe binds getaddrinfo to, refuses every
// lookup, a numeric address included. libsmb2, libnfs, curl and Cemu's DSU client all go through
// getaddrinfo, so a network share given by its IP address could not be reached ("no address for
// 192.168.2.1 (lookup error 4)" in a console run of 8f50990a). ps5/tools/link-title.sh binds both names
// here in place of the recipe's: an IPv4 address is parsed; a name is asked of the console's resolver
// (libSceNet). The title speaks IPv4 only, as Crux2 does.

#include "diag/bootlog.h"

#include <arpa/inet.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>

extern "C"
{
	// libSceNet; no SDK header declares these.
	int sceNetInit(void);
	int sceNetPoolCreate(const char* name, int size, int flags);
	int sceNetPoolDestroy(int pool);
	int sceNetResolverCreate(const char* name, int pool, int flags);
	int sceNetResolverStartNtoa(int resolver, const char* hostname, struct in_addr* address, int timeout, int retries, int flags);
	int sceNetResolverStartAton(int resolver, const struct in_addr* address, char* hostname, int hostnameLength, int timeout, int retries, int flags);
	int sceNetResolverDestroy(int resolver);
}

namespace
{
	// Asks the console's resolver: `ask` gets it, and gives its answer. 0, or EAI_*.
	template<typename Ask>
	int Resolve(Ask ask)
	{
		static bool initialised = false;
		if (!initialised)
		{
			(void)sceNetInit();
			initialised = true;
		}
		const int pool = sceNetPoolCreate("cemu_resolver", 64 * 1024, 0);
		if (pool < 0)
		{
			ps5::bootlog::Line("net: resolver: sceNetPoolCreate failed (%#x)", (unsigned)pool);
			return EAI_FAIL;
		}
		int result = EAI_NONAME;
		const int resolver = sceNetResolverCreate("cemu_resolver", pool, 0);
		if (resolver < 0)
		{
			ps5::bootlog::Line("net: resolver: sceNetResolverCreate failed (%#x)", (unsigned)resolver);
			result = EAI_FAIL;
		}
		else
		{
			result = ask(resolver) < 0 ? EAI_NONAME : 0;
			(void)sceNetResolverDestroy(resolver);
		}
		(void)sceNetPoolDestroy(pool);
		return result;
	}

	int ResolveName(const char* name, struct in_addr* address)
	{
		return Resolve([&](int resolver) {
			const int rc = sceNetResolverStartNtoa(resolver, name, address, 0, 0, 0);
			if (rc < 0)
				ps5::bootlog::Line("net: resolver: %s was not found (%#x)", name, (unsigned)rc);
			return rc;
		});
	}
}

extern "C" int ps5compat_getaddrinfo(const char* node, const char* service, const struct addrinfo* hints, struct addrinfo** result)
{
	if (!result)
		return EAI_FAIL;
	*result = nullptr;
	if (!node && !service)
		return EAI_NONAME;

	const int flags = hints ? hints->ai_flags : 0;
	const int family = hints ? hints->ai_family : AF_UNSPEC;
	if (family != AF_UNSPEC && family != AF_INET)
		return EAI_FAMILY;

	int socktype = hints ? hints->ai_socktype : 0;
	int protocol = hints ? hints->ai_protocol : 0;
	if (socktype == 0)
		socktype = SOCK_STREAM;
	if (protocol == 0)
		protocol = socktype == SOCK_DGRAM ? IPPROTO_UDP : IPPROTO_TCP;

	long port = 0;
	if (service && service[0])
	{
		char* end = nullptr;
		port = std::strtol(service, &end, 10);
		if (!end || *end != '\0')
		{
			if (std::strcmp(service, "http") == 0)
				port = 80;
			else if (std::strcmp(service, "https") == 0)
				port = 443;
			else if (std::strcmp(service, "microsoft-ds") == 0)
				port = 445;
			else if (std::strcmp(service, "nfs") == 0)
				port = 2049;
			else if (std::strcmp(service, "sunrpc") == 0)
				port = 111;
			else
				return EAI_SERVICE;
		}
		if (port < 0 || port > 65535)
			return EAI_SERVICE;
	}

	struct in_addr address;
	std::memset(&address, 0, sizeof(address));
	if (!node)
		address.s_addr = htonl((flags & AI_PASSIVE) ? INADDR_ANY : INADDR_LOOPBACK);
	else if (inet_pton(AF_INET, node, &address) != 1)
	{
		if (flags & AI_NUMERICHOST)
			return EAI_NONAME;
		const int error = ResolveName(node, &address);
		if (error != 0)
			return error;
	}

	// One allocation: the entry, then its address.
	auto* info = static_cast<struct addrinfo*>(std::calloc(1, sizeof(struct addrinfo) + sizeof(struct sockaddr_in)));
	if (!info)
		return EAI_MEMORY;
	auto* sin = reinterpret_cast<struct sockaddr_in*>(info + 1);
	sin->sin_len = sizeof(*sin);
	sin->sin_family = AF_INET;
	sin->sin_port = htons(static_cast<uint16_t>(port));
	sin->sin_addr = address;
	info->ai_flags = flags;
	info->ai_family = AF_INET;
	info->ai_socktype = socktype;
	info->ai_protocol = protocol;
	info->ai_addrlen = sizeof(*sin);
	info->ai_addr = reinterpret_cast<struct sockaddr*>(sin);
	if ((flags & AI_CANONNAME) && node)
		info->ai_canonname = strdup(node);
	*result = info;
	return 0;
}

extern "C" void ps5compat_freeaddrinfo(struct addrinfo* info)
{
	while (info)
	{
		struct addrinfo* const next = info->ai_next;
		std::free(info->ai_canonname);
		std::free(info);
		info = next;
	}
}

// An address as text, or with its name where it has one
extern "C" int ps5compat_getnameinfo(const struct sockaddr* address, socklen_t addressLength, char* host, size_t hostLength, char* service, size_t serviceLength, int flags)
{
	if (!address || addressLength < sizeof(struct sockaddr_in) || address->sa_family != AF_INET)
		return EAI_FAMILY;
	struct sockaddr_in own;
	std::memcpy(&own, address, sizeof(own));
	if (service && serviceLength != 0 && std::snprintf(service, serviceLength, "%u", ntohs(own.sin_port)) >= static_cast<int>(serviceLength))
		return EAI_OVERFLOW;
	if (!host || hostLength == 0)
		return 0;
	if (!(flags & NI_NUMERICHOST))
	{
		char name[256] = {}; // the longest a name can be
		const int error = Resolve([&](int resolver) { return sceNetResolverStartAton(resolver, &own.sin_addr, name, sizeof(name), 0, 0, 0); });
		name[sizeof(name) - 1] = '\0';
		if (error == 0 && name[0])
			return std::snprintf(host, hostLength, "%s", name) >= static_cast<int>(hostLength) ? EAI_OVERFLOW : 0;
		if (flags & NI_NAMEREQD)
			return EAI_NONAME;
	}
	return inet_ntop(AF_INET, &own.sin_addr, host, static_cast<socklen_t>(hostLength)) ? 0 : EAI_OVERFLOW;
}
