# Copyright 2026 Jan Claussen
# SPDX-License-Identifier: Apache-2.0

"""
Integration test: drives server_main with the real aioesphomeapi client,
the same library Home Assistant uses.

    python integration_test.py ./build/server_main [--noise]
"""

import argparse
import asyncio
import base64
import os
import sys

import aioesphomeapi
from aioesphomeapi import (
    APIClient,
    LightState,
    MediaPlayerCommand,
    SwitchInfo,
    VoiceAssistantAudioSettings,
    VoiceAssistantEventType,
    VoiceAssistantTimerEventType,
)

PSK = base64.b64encode(bytes(range(32))).decode()


class Server:
    def __init__(self, binary: str, port: int, noise: bool):
        self.args = [binary, str(port)] + ([PSK] if noise else [])
        self.lines: list[str] = []
        self.proc = None
        self.events = asyncio.Queue()

    async def start(self):
        self.proc = await asyncio.create_subprocess_exec(
            *self.args, stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE
        )
        asyncio.get_running_loop().create_task(self._pump())
        await self.wait_for("READY")

    async def _pump(self):
        while True:
            line = await self.proc.stdout.readline()
            if not line:
                return
            text = line.decode().rstrip()
            print("  [server]", text)
            self.lines.append(text)
            await self.events.put(text)

    async def wait_for(self, prefix: str, timeout: float = 5.0) -> str:
        async def _wait():
            while True:
                line = await self.events.get()
                if line.startswith(prefix):
                    return line

        return await asyncio.wait_for(_wait(), timeout)

    def send(self, cmd: str):
        self.proc.stdin.write((cmd + "\n").encode())

    async def stop(self):
        self.send("quit")
        await asyncio.wait_for(self.proc.wait(), 5)


def check(cond, msg):
    if not cond:
        raise AssertionError(msg)
    print("  ok:", msg)


async def run(binary: str, noise: bool, port: int):
    server = Server(binary, port, noise)
    await server.start()

    client = APIClient("127.0.0.1", port, None, noise_psk=PSK if noise else None)
    await client.connect(login=True)
    print("connected, api version", client.api_version)

    info = await client.device_info()
    check(info.name == "pinevoice-test", "device name")
    check(info.mac_address == "02:11:22:33:44:55", "mac address")
    check(info.manufacturer == "Pine64", "manufacturer")
    check(info.voice_assistant_feature_flags & 1, "voice assistant feature flag")
    check(info.voice_assistant_feature_flags & 4, "api audio feature flag")

    entities, services = await client.list_entities_services()
    by_id = {e.object_id: e for e in entities}
    print("  entities:", sorted(by_id))
    check(len(entities) == 8, "all entities listed")
    check(isinstance(by_id["mute"], SwitchInfo), "mute is a switch")
    sel = by_id["wake_word_sensitivity"]
    check(list(sel.options) == ["Slightly sensitive", "Moderately sensitive", "Very sensitive"],
          "select options")
    mp = by_id["media_player"]
    check(len(mp.supported_formats) == 2, "media player formats")
    check(mp.supported_formats[1].purpose == 1, "announcement format purpose")
    led = by_id["led_ring"]
    check(list(led.effects) == ["Rainbow", "Twinkle"], "light effects")

    # ---- states -------------------------------------------------------
    states: dict = {}
    state_event = asyncio.Event()

    def on_state(state):
        states[(type(state).__name__, state.key)] = state
        state_event.set()

    client.subscribe_states(on_state)
    await asyncio.sleep(0.5)
    check(("SwitchState", by_id["wake_sound"].key) in states, "initial switch state received")
    check(states[("SwitchState", by_id["wake_sound"].key)].state is True, "wake_sound initially on")
    led_state = states[("LightState", led.key)]
    check(isinstance(led_state, LightState) and abs(led_state.brightness - 0.66) < 0.01,
          "light brightness")

    # ---- commands -----------------------------------------------------
    state_event.clear()
    client.switch_command(by_id["mute"].key, True)
    await server.wait_for("EVENT switch mute 1")
    await asyncio.wait_for(state_event.wait(), 2)
    check(states[("SwitchState", by_id["mute"].key)].state is True, "switch state published")

    client.light_command(led.key, state=True, brightness=0.8, rgb=(1.0, 0.0, 0.5))
    line = await server.wait_for("EVENT light")
    check("state=1/1" in line and "brightness=1/0.80" in line and "rgb=1/1.00,0.00,0.50" in line,
          "light command decoded")

    client.select_command(sel.key, "Very sensitive")
    await server.wait_for("EVENT select wake_word_sensitivity 2")

    client.button_command(by_id["restart"].key)
    await server.wait_for("EVENT button restart")

    client.media_player_command(mp.key, volume=0.7)
    line = await server.wait_for("EVENT media")
    check("vol=1/0.70" in line, "media volume command")

    client.media_player_command(mp.key, media_url="http://x/y.mp3", announcement=True)
    line = await server.wait_for("EVENT media")
    check("url=1/http://x/y.mp3" in line and "ann=1/1" in line, "media url command")

    # ---- device-initiated updates ------------------------------------
    events_seen = []

    def on_event(ev):
        events_seen.append(ev)

    # events arrive via subscribe_states as EventInfo state updates
    server.send("event")
    await asyncio.sleep(0.3)
    ev_states = [s for k, s in states.items() if k[0] == "Event"]
    check(any(getattr(s, "event_type", "") == "double_press" for s in ev_states),
          "event entity triggered")

    server.send("press")
    await asyncio.sleep(0.3)
    check(states[("BinarySensorState", by_id["center_button"].key)].state is True,
          "binary sensor publish")

    # ---- voice assistant ---------------------------------------------
    va_started = asyncio.Event()
    audio_chunks = []
    audio_done = asyncio.Event()

    async def handle_start(conversation_id, flags, audio_settings, wake_word_phrase):
        print("  [client] VA start", conversation_id, flags, audio_settings, wake_word_phrase)
        check(wake_word_phrase == "okay_nabu", "wake word phrase")
        check(audio_settings.volume_multiplier == 1.0, "audio settings")
        va_started.set()
        return 0  # 0 = use API audio

    async def handle_stop(abort: bool):
        print("  [client] VA stop abort=", abort)

    async def handle_audio(data: bytes, data2: bytes = b""):
        print("  [client] audio", len(data))
        audio_chunks.append(data)
        if len(audio_chunks) >= 2:
            audio_done.set()

    async def handle_announcement_finished(success: bool):
        print("  [client] announce finished", success)

    unsub = client.subscribe_voice_assistant(
        handle_start=handle_start,
        handle_stop=handle_stop,
        handle_audio=handle_audio,
        handle_announcement_finished=handle_announcement_finished,
    )
    await server.wait_for("VA subscribed=1")

    server.send("wake")
    await asyncio.wait_for(va_started.wait(), 3)
    await server.wait_for("VA response error=0")
    await asyncio.wait_for(audio_done.wait(), 3)
    check(len(audio_chunks[0]) == 1024, "api audio chunk received")

    client.send_voice_assistant_event(VoiceAssistantEventType.VOICE_ASSISTANT_RUN_START, None)
    await server.wait_for("VA event 1")
    client.send_voice_assistant_event(
        VoiceAssistantEventType.VOICE_ASSISTANT_TTS_END, {"url": "http://ha/tts.mp3"}
    )
    line = await server.wait_for("VA event 8")
    check("url=http://ha/tts.mp3" in line, "event data decoded")

    client.send_voice_assistant_timer_event(
        VoiceAssistantTimerEventType.VOICE_ASSISTANT_TIMER_STARTED, "t1", "Pizza", 600, 599, True
    )
    line = await server.wait_for("VA timer")
    check("id=t1 name=Pizza total=600 left=599 active=1" in line, "timer event decoded")

    ann = await client.send_voice_assistant_announcement_await_response(
        "http://ha/announce.mp3", 5.0, "hello", preannounce_media_id="http://ha/pre.mp3",
    )
    line = await server.wait_for("VA announce")
    check("media=http://ha/announce.mp3" in line and "text=hello" in line
          and "pre=http://ha/pre.mp3" in line, "announce decoded")
    check(ann.success is True, "announce finished reported")

    conf = await client.get_voice_assistant_configuration(5.0)
    check([w.id for w in conf.available_wake_words] == ["okay_nabu", "hey_jarvis", "hey_mycroft"],
          "available wake words")
    check(list(conf.active_wake_words) == ["okay_nabu"], "active wake words")
    check(conf.max_active_wake_words == 2, "max active wake words")

    await client.set_voice_assistant_configuration(["hey_jarvis", "okay_nabu"])
    await server.wait_for("VA set_config hey_jarvis okay_nabu")

    server.send("stop")
    await asyncio.sleep(0.3)

    unsub()
    await server.wait_for("VA subscribed=0")

    await client.disconnect()

    if not noise:
        # Provision an encryption key the way Home Assistant does, then the
        # next connection must require it.
        client = APIClient("127.0.0.1", port, None)
        await client.connect(login=True)
        info = await client.device_info()
        check(info.api_encryption_supported, "advertises key provisioning")
        new_key = bytes(range(32, 64))
        # Home Assistant sends the key as base64 text, like in an ESPHome YAML
        check(await client.noise_encryption_set_key(base64.b64encode(new_key)) is True, "key accepted")
        await server.wait_for("KEY" + new_key.hex())
        await client.disconnect()

        client = APIClient("127.0.0.1", port, None, noise_psk=base64.b64encode(new_key).decode())
        await client.connect(login=True)
        info = await client.device_info()
        check(info.name == "pinevoice-test", "reconnect with provisioned key")
        await client.disconnect()

        client = APIClient("127.0.0.1", port, None)
        try:
            await client.connect(login=True)
            raise AssertionError("plaintext connect after provisioning succeeded")
        except aioesphomeapi.APIConnectionError:
            print("  ok: plaintext refused after provisioning")

    await server.stop()
    print("PASS", "noise" if noise else "plaintext")


async def test_wrong_psk(binary: str, port: int):
    server = Server(binary, port, True)
    await server.start()
    bad = base64.b64encode(bytes(32)).decode()
    client = APIClient("127.0.0.1", port, None, noise_psk=bad)
    try:
        await client.connect(login=True)
        raise AssertionError("connect with wrong psk succeeded")
    except aioesphomeapi.InvalidEncryptionKeyAPIError:
        print("  ok: wrong psk rejected with InvalidEncryptionKeyAPIError")
    finally:
        await server.stop()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("binary")
    ap.add_argument("--port", type=int, default=16053)
    args = ap.parse_args()

    asyncio.run(run(args.binary, False, args.port))
    asyncio.run(run(args.binary, True, args.port + 1))
    asyncio.run(test_wrong_psk(args.binary, args.port + 2))


if __name__ == "__main__":
    main()
