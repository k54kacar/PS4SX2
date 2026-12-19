/* SPDX-License-Identifier: GPL-3.0+
 * (AI-assisted) What LLVM's profile runtime needs and the PS4 build leaves out (profile-runtime.cmake):
 * the host name, only used for a %h in the counts file's name, which PS4SX2 doesn't use. */
#include <string.h>

__attribute__((visibility("hidden"))) int lprofGetHostName(char* Name, int Len)
{
	if (Len <= 0)
		return -1;
	strncpy(Name, "ps4", (size_t)Len);
	Name[Len - 1] = 0;
	return 0;
}
