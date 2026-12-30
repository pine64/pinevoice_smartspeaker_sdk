// Copyright 2026 Jan Claussen
// SPDX-License-Identifier: Apache-2.0

/*
 * Platform glue for the ESPHome native API server. Everything the library
 * needs from the OS goes through this header so the same sources build on
 * the YoC/AliOS E907 firmware and on a POSIX host for the test-suite.
 */

#ifndef ESPHOME_API_PORT_H_
#define ESPHOME_API_PORT_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*ea_thread_fn_t)(void *arg);

typedef struct ea_mutex ea_mutex_t;

/* Spawn a detached thread. Returns 0 on success. */
int ea_port_thread_create(const char *name, ea_thread_fn_t fn, void *arg,
			  size_t stack_size, int prio);

ea_mutex_t *ea_port_mutex_new(void);
void ea_port_mutex_free(ea_mutex_t *m);
void ea_port_mutex_lock(ea_mutex_t *m);
void ea_port_mutex_unlock(ea_mutex_t *m);

/* Monotonic milliseconds. */
uint32_t ea_port_now_ms(void);
void ea_port_msleep(uint32_t ms);

/* Fill buf with cryptographically strong random bytes. Returns 0 on success. */
int ea_port_random(uint8_t *buf, size_t len);

enum ea_log_level {
	EA_LOG_ERROR,
	EA_LOG_WARN,
	EA_LOG_INFO,
	EA_LOG_DEBUG,
};

void ea_port_log(enum ea_log_level level, const char *tag, const char *fmt, ...);

#define EA_LOGE(tag, ...) ea_port_log(EA_LOG_ERROR, tag, __VA_ARGS__)
#define EA_LOGW(tag, ...) ea_port_log(EA_LOG_WARN, tag, __VA_ARGS__)
#define EA_LOGI(tag, ...) ea_port_log(EA_LOG_INFO, tag, __VA_ARGS__)
#define EA_LOGD(tag, ...) ea_port_log(EA_LOG_DEBUG, tag, __VA_ARGS__)

#ifdef __cplusplus
}
#endif

#endif /* ESPHOME_API_PORT_H_ */
