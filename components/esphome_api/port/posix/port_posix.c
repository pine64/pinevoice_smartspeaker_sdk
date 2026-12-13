// Copyright 2026 Jan Claussen
// SPDX-License-Identifier: Apache-2.0

/* POSIX implementation of esphome_api/port.h, used by the host tests. */

#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include "esphome_api/port.h"

struct ea_mutex {
	pthread_mutex_t m;
};

struct thread_start {
	ea_thread_fn_t fn;
	void *arg;
};

static void *thread_trampoline(void *p)
{
	struct thread_start s = *(struct thread_start *)p;

	free(p);
	s.fn(s.arg);

	return NULL;
}

int ea_port_thread_create(const char *name, ea_thread_fn_t fn, void *arg,
			  size_t stack_size, int prio)
{
	struct thread_start *s = malloc(sizeof(*s));
	pthread_attr_t attr;
	pthread_t tid;
	int ret;

	(void)name;
	(void)prio;

	if (!s)
		return -1;

	s->fn = fn;
	s->arg = arg;

	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);

	if (stack_size)
		pthread_attr_setstacksize(&attr, stack_size < 65536 ? 65536 : stack_size);

	ret = pthread_create(&tid, &attr, thread_trampoline, s);
	pthread_attr_destroy(&attr);

	if (ret)
		free(s);

	return ret ? -1 : 0;
}

ea_mutex_t *ea_port_mutex_new(void)
{
	ea_mutex_t *m = malloc(sizeof(*m));

	if (m)
		pthread_mutex_init(&m->m, NULL);

	return m;
}

void ea_port_mutex_free(ea_mutex_t *m)
{
	if (!m)
		return;

	pthread_mutex_destroy(&m->m);
	free(m);
}

void ea_port_mutex_lock(ea_mutex_t *m)
{
	pthread_mutex_lock(&m->m);
}

void ea_port_mutex_unlock(ea_mutex_t *m)
{
	pthread_mutex_unlock(&m->m);
}

uint32_t ea_port_now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);

	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

void ea_port_msleep(uint32_t ms)
{
	usleep(ms * 1000);
}

int ea_port_random(uint8_t *buf, size_t len)
{
	int fd = open("/dev/urandom", O_RDONLY);
	size_t got = 0;

	if (fd < 0)
		return -1;

	while (got < len) {
		ssize_t n = read(fd, buf + got, len - got);

		if (n <= 0)
			break;

		got += (size_t)n;
	}

	close(fd);

	return got == len ? 0 : -1;
}

void ea_port_log(enum ea_log_level level, const char *tag, const char *fmt, ...)
{
	static const char lvl[] = { 'E', 'W', 'I', 'D' };
	va_list ap;

	fprintf(stderr, "[%c][%s] ", lvl[level], tag);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}
