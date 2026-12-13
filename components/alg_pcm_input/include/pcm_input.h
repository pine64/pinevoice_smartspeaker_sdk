/*
 * Copyright (C) 2019-2022 Alibaba Group Holding Limited
 */

#ifndef __PCM_INPUT_H__
#define __PCM_INPUT_H__

#include <aos/aos.h>
#include <voice_ipc.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* Legacy names for the ids shared with the C906, see voice_ipc.h. */
#define IPC_CMD_PCM_START            VIPC_CMD_PCM_START
#define KWS_WEAKUP_EVENT             VIPC_EVT_KWS_WAKEUP
#define PCM_DATA_EVENT               VIPC_EVT_PCM_DATA
#define SESSION_STOP_EVENT           VIPC_CMD_SESSION_STOP
#define SESSION_START_EVENT          VIPC_CMD_SESSION_START
#define IPC_CMD_PCM_DATA_SEND        VIPC_CMD_PCM_DATA_SEND

/**
 * Control events from the algorithm core that are not audio (VIPC_EVT_STATUS).
 * The payload is only valid during the callback.
 */
typedef void (*pcm_input_ctrl_event_t)(int event, void *data, int len);
void pcm_input_set_ctrl_event_cb(pcm_input_ctrl_event_t cb);

/**
 * True once the IPC channel to the algorithm core exists (after the mic
 * service started). epm_ipc_msg_send() fails before that.
 */
bool pcm_input_is_ready(void);

/**
 * Send a control message to the algorithm core (VIPC_CMD_*).
 * @return 0 on success, -1 if the channel is not ready yet
 */
int epm_ipc_msg_send(int event, void *data, int len);

/**
 * @brief 节点测试命令注册
 * @return void
 */
void cli_reg_cmd_pcminput(void);


#ifdef __cplusplus
}
#endif

#endif
