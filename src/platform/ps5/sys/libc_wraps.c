/* Cemu-PS5 - sysconf and pthread_exit for the whole title, wrapped at the link (--wrap).
 * SPDX-FileCopyrightText: 2026 Press5elect
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
 *
 * The platform layer's ps5_sysconf and ps5_pthread_exit end by calling sysconf and pthread_exit,
 * meaning the console's own. Bound over those names with --defsym (as ps5/tools/link-title.sh
 * once did), that call reached the stand-in itself: ps5_sysconf(_SC_PAGESIZE), asked by Mesa's
 * disk cache when RADV makes its device, called itself until the stack ran out (a console run of
 * 15b71184: SIGSEGV at the start, the same frame 32 deep). pthread_exit would have done the same.
 *
 * So both are wrapped instead: every reference to the name in the title, RADV and the platform
 * layer included, comes here, and __real_* is the console's export. The wrappers keep what the
 * stand-ins add (the CPUs a title's threads run on; the thread_local destructors first) and never
 * call the stand-ins, whose own sysconf and pthread_exit now come back here.
 */

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <unistd.h>

long __real_sysconf(int name);
void __real_pthread_exit(void *value) __attribute__((noreturn));
int scePthreadGetaffinity(pthread_t thread, uint64_t *mask);
void ps5p_run_thread_destructors(void);

long
__wrap_sysconf(int name)
{
	if (name == _SC_NPROCESSORS_ONLN || name == _SC_NPROCESSORS_CONF) {
		/* ps5_sysconf's answer: the CPUs in the first caller's affinity mask (thirteen on the
		 * console, where sysconf says 16), read once. */
		static atomic_long cpus;
		long known = atomic_load(&cpus);
		if (known > 0)
			return known;
		uint64_t mask = 0;
		if (scePthreadGetaffinity(pthread_self(), &mask) == 0 && mask != 0) {
			known = __builtin_popcountll(mask);
			atomic_store(&cpus, known);
			return known;
		}
	}
	return __real_sysconf(name);
}

void
__wrap_pthread_exit(void *value)
{
	/* ps5_pthread_exit's order: the thread_local destructors first, as a start routine
	 * returning would run them. */
	ps5p_run_thread_destructors();
	__real_pthread_exit(value);
}
