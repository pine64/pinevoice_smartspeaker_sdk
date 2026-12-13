// Copyright 2026 Jan Claussen
// SPDX-License-Identifier: Apache-2.0

/* YoC / AliOS Things implementation of esphome_api/port.h for the E907. */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include <aos/kernel.h>
#include <ulog/ulog.h>
#include <mbedtls/entropy.h>

#include "esphome_api/port.h"

struct ea_mutex {
	aos_mutex_t m;
};

int ea_port_thread_create(const char *name, ea_thread_fn_t fn, void *arg,
			  size_t stack_size, int prio)
{
	aos_task_t task;

	(void)prio;

	return aos_task_new_ext(&task, name, fn, arg, stack_size, AOS_DEFAULT_APP_PRI);
}

ea_mutex_t *ea_port_mutex_new(void)
{
	ea_mutex_t *m = aos_malloc(sizeof(*m));

	if (!m)
		return NULL;

	if (aos_mutex_new(&m->m)) {
		aos_free(m);
		return NULL;
	}

	return m;
}

void ea_port_mutex_free(ea_mutex_t *m)
{
	if (!m)
		return;

	aos_mutex_free(&m->m);
	aos_free(m);
}

void ea_port_mutex_lock(ea_mutex_t *m)
{
	aos_mutex_lock(&m->m, AOS_WAIT_FOREVER);
}

void ea_port_mutex_unlock(ea_mutex_t *m)
{
	aos_mutex_unlock(&m->m);
}

uint32_t ea_port_now_ms(void)
{
	return (uint32_t)aos_now_ms();
}

void ea_port_msleep(uint32_t ms)
{
	aos_msleep(ms);
}

/* The SDK's mbedtls port exposes the TRNG through the entropy hardware poll. */
extern int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen);

int ea_port_random(uint8_t *buf, size_t len)
{
	size_t got = 0;

	while (got < len) {
		size_t olen = 0;

		if (mbedtls_hardware_poll(NULL, buf + got, len - got, &olen) || !olen)
			return -1;

		got += olen;
	}

	return 0;
}

void ea_port_log(enum ea_log_level level, const char *tag, const char *fmt, ...)
{
	char msg[160];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);

	switch (level) {
	case EA_LOG_ERROR:
		LOGE(tag, "%s", msg);
		break;
	case EA_LOG_WARN:
		LOGW(tag, "%s", msg);
		break;
	case EA_LOG_INFO:
		LOGI(tag, "%s", msg);
		break;
	default:
		LOGD(tag, "%s", msg);
		break;
	}
}
