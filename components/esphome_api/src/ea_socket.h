// Copyright 2026 Jan Claussen
// SPDX-License-Identifier: Apache-2.0

/*
 * BSD socket includes for the two targets: a POSIX host and the lwip stack
 * of the YoC firmware (compat socket API, TCP options in lwip/sockets.h).
 */

#ifndef ESPHOME_API_SOCKET_H_
#define ESPHOME_API_SOCKET_H_

#include <errno.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#if defined(__linux__) || defined(__APPLE__)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#else
#include <lwip/inet.h>
#include <lwip/sockets.h>
#endif

#endif /* ESPHOME_API_SOCKET_H_ */
