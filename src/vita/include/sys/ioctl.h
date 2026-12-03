// [Vita] Only FIONBIO is needed (i_net.cpp sets its UDP socket non-blocking);
// the Vita network stack does that with the SO_NONBLOCK socket option.
#pragma once
#include <sys/socket.h>
#ifndef FIONBIO
#define FIONBIO 0x8004667e
#endif
#ifdef __cplusplus
extern "C" {
#endif
static inline int ioctl(int fd, unsigned long req, void *arg)
{
	if (req == FIONBIO)
	{
		int on = *(int *)arg ? 1 : 0;
		return setsockopt(fd, SOL_SOCKET, SO_NONBLOCK, &on, sizeof(on));
	}
	return -1;
}
#ifdef __cplusplus
}
#endif
