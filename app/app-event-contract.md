# Bluetooth smartwatch app-layer event contract

> Verified against the code on 2026-12-11. The code is the source of truth:
> re-derive these tables with
> `rg -n 'app_event_publish(_isr)?\(' applications/app --glob '*.c'` and
> `rg -n 'app_event_subscribe\(' applications/app --glob '*.c'`.
> Event ids themselves live in `app_core/app_event_defs.h`.

## Bus basics

- One dispatcher task (`app_task`). `app_event_publish()` copies the payload
  into a fixed 32-byte queue slot and returns; every subscriber callback runs
  serially on `app_task`, so callbacks must not block.
- Payloads are scalars or documented fixed byte layouts. Nothing larger than
  32 bytes goes through the bus; consumers read big data through getters on the
  owning module.
- ISR producers use `app_event_publish_isr()` (never blocks, drops on a full
  queue). Subscribe from `module.init()`; publish only after bring-up.
- Event id ranges: `0x100` BLE, `0x200` power, `0x300` time, `0x400` setting,
  `0x500` health, `0x600` media, `0x700` phone, `0x800` notify, `0x900`
  reserved (OTA), `0xA00` user bind, `0xB00` on-demand requests, `0xC00`
  record, `0xD00` god, `0xE00` KWS, `0xF00` VAD, `0x1000` audio lifecycle,
  `0x1100` health data service.

## app_period

Owns the wall-clock boundary events off the POSIX RTC (`/dev/rtc0`) and the
only descriptor on that device. Other modules read and set the clock through
`app_period_now()` / `app_period_set()` and never open `/dev/rtc0` themselves.

### Publish

| Module | Published event | Payload | Publish timing |
| --- | --- | --- | --- |
| app_period | `EVT_TIME_DAY_CHANGED` (`0x0303`) | `uint32_t` wall clock sec | RTC 1 Hz callback when `now % 86400 == 0`; published before the 15-minute tick at midnight |
| app_period | `EVT_TIME_TICK_15MIN` (`0x0302`) | `uint32_t` wall clock sec | RTC 1 Hz callback when `now % 900 == 0` (:00/:15/:30/:45) |
| app_period | `EVT_TIME_TICK_1MIN` (`0x0304`) | `uint32_t` wall clock sec | RTC 1 Hz callback when `now % 60 == 0` (:00 of each minute) |

All are published from ISR context via `app_event_publish_isr()`. The payload
is the boundary second itself, not the moment of delivery.

### Subscribe

None.

## app_power

Battery percentage, charger state, and on-demand voltage measurement.

### Publish

| Module | Published event | Payload | Publish timing |
| --- | --- | --- | --- |
| app_power | `EVT_POWER_LEVEL` (`0x0200`) | `uint8_t` percent | Charger SOC callback when the percentage changes, after `power_init()` completed |
| app_power | `EVT_POWER_LOW` (`0x0201`) | none | Edge-triggered when SOC crosses to `<= 20%` |
| app_power | `EVT_POWER_CHARGING` (`0x0202`) | `uint8_t` 0 = discharging, 1 = charging | Charger state callback on change |
| app_power | `EVT_POWER_VOLTAGE_RSP` (`0x0B03`) | `int16_t` millivolts | Immediately answering `EVT_POWER_VOLTAGE_REQ` |

The initial battery and charging values are not broadcast at init; consumers
read them with `app_power_get_battery()` / `app_power_get_charging()`.

### Subscribe

| Module | Subscribed event | Callback | Purpose |
| --- | --- | --- | --- |
| app_power | `EVT_POWER_VOLTAGE_REQ` (`0x0B02`) | `on_power_voltage_request` | Trigger one ADC read and publish `EVT_POWER_VOLTAGE_RSP` |

## app_setting

Persistent user settings shared by the protocol and UI layers, backed by the
FlashDB `env` KVDB. `EVT_SETTING_CHANGED` (`0x0400`, payload `uint8_t`
HoneyProtocol 0x02 key number) fires after a setting was persisted.

### Publish

| Module | Published event | Payload | Publish timing |
| --- | --- | --- | --- |
| app_setting | `EVT_SETTING_CHANGED` (`0x0400`) | `uint8_t` key id (0x02 key number) | After a setter persisted the new value |

### Subscribe

None.

## app_bluetooth

BLE/BR-EDR stack plus the profiles that live on it (HFP, AVRCP, SPP). Phone
and media events are published from these profile files, not from a separate
module.

### Publish

| Module | Published event | Payload | Publish timing |
| --- | --- | --- | --- |
| app_bluetooth | `EVT_BLE_CONNECTED` (`0x0100`) | none | GAP LE connected |
| app_bluetooth | `EVT_BLE_DISCONNECTED` (`0x0101`) | none | GAP LE disconnected |
| app_bluetooth | `EVT_BLE_CONN_PARAM` (`0x0102`) | `uint16_t[4]`: interval (1.25 ms units), latency, supervision timeout (10 ms units), ATT MTU | On connection accept and on every successful conn-param update |
| app_bluetooth | `EVT_MEDIA_STATE_CHANGED` (`0x0600`) | `uint8_t` state: 0 idle, 1 playing, 2 paused | AVRCP connected (paused), play-status change, disconnected (idle) |
| app_bluetooth | `EVT_MEDIA_METADATA` (`0x0601`) | none; read via `app_media_track_title()` / `app_media_track_artist()` | AVRCP element attributes arrive, and on disconnect |
| app_bluetooth | `EVT_MEDIA_VOLUME_CHANGED` (`0x0602`) | `uint8_t` percent | AVRCP absolute volume applied |
| app_bluetooth | `EVT_PHONE_STATE_CHANGED` (`0x0700`) | `uint8_t`: 0 disconnected, 1 idle, 2 incoming, 3 dialing, 4 active | HFP call status transition |
| app_bluetooth | `EVT_PHONE_RING` (`0x0701`) | none | Transition into `APP_BT_PHONE_INCOMING` |
| app_bluetooth | `EVT_PHONE_NUMBER_CHANGED` (`0x0702`) | none; read via `app_phone_peer_number()` | Caller number changed |
| app_bluetooth | `EVT_PHONE_MUTED_CHANGED` (`0x0703`) | `bool` | Mute command applied, and on call end / HF disconnect |
| app_bluetooth | `EVT_PHONE_ROUTE_CHANGED` (`0x0704`) | `bool`, `true` = audio on the watch | HFP audio route request accepted; reset to `true` on call end / HF disconnect |
| app_bluetooth | `EVT_RECORD_START_REQ` (`0x0C00`) | none | SPP "user mic" capture session enabled |
| app_bluetooth | `EVT_RECORD_STOP_REQ` (`0x0C01`) | `uint8_t` (`app_record_stop_reason_t`) | SPP "user mic" capture session disabled |
| app_bluetooth | `EVT_AUDIO_READY` (`0x1000`) | none | Once from `app_bt_task` after `audio_mgr_init()` succeeds (`CONFIG_REALTEK_SUBSYS_AUDIO`) |

### Subscribe

None.

## app_protocol (watch_l2)

L2 command handlers. Publishes the requests other modules own, and caches the
responses it needs for L2 replies.

### Publish

| Module | Published event | Payload | Publish timing |
| --- | --- | --- | --- |
| app_protocol | `EVT_TIME_SYNCED` (`0x0300`) | `uint32_t` wall clock sec | After `HMI_L2_SET_TIME` was written to the RTC successfully |
| app_protocol | `EVT_USER_BOUND` (`0x0A00`) | none | Binding handshake succeeded |
| app_protocol | `EVT_USER_UNBOUND` (`0x0A01`) | none | `HMI_L2_UNBIND` received and the stored user id deleted |
| app_protocol | `EVT_HAPTIC_REQUEST` (`0x0B00`) | `uint32_t` packed: `[7:0]` action, `[15:8]` strength %, `[31:16]` duration ms | Factory command asks for a vibration |
| app_protocol | `EVT_POWER_VOLTAGE_REQ` (`0x0B02`) | none | Factory command asks for battery voltage |
| app_protocol | `EVT_HEALTH_MEASURE_REQ` (`0x0B01`) | `uint8_t` (`APP_HEALTH_REQ_HR_START` / `_HR_STOP`) | Factory command starts/stops heart-rate measurement |
| app_protocol | `EVT_VOICE_PROMPT_REQ` (`0x0B04`) | `uint16_t` packed: `[7:0]` index, `[15:8]` language | Factory command requests a voice prompt |
| app_protocol | `EVT_RECORD_START_REQ` (`0x0C00`) | none | Phone requests recording |
| app_protocol | `EVT_RECORD_STOP_REQ` (`0x0C01`) | `uint8_t` (`APP_RECORD_STOP_CANCELLED_BY_PHONE`) | Phone cancels recording |
| app_protocol | `EVT_GOD_SYSTEM_CONFIG_UPDATE_END` (`0x0D00`) | `[const uint8_t *buf][uint32_t size]` | God-mode config image fully received and CRC-checked; `app_god` owns `buf` until DONE |
| app_protocol | `EVT_HEALTH_DATA_REQ` (`0x1100`) | `uint8_t[2]`: `[0]` op (`APP_HEALTH_OP_*`), `[1]` `app_health_domain_t` (COUNT/NEXT/COMMIT; omitted means PEDO) | Health sync / factory code needs one multi-domain history record or today's rollup |
| app_protocol | `EVT_HEALTH_SYNC_STATUS` (`0x1102`) | `uint8_t` `watch_l2_health_sync_state_t` | Sync session state changed (count / transfer / wait-ACK / commit / idle) |
| app_protocol | `EVT_NOTIFY_FIND_WATCH_TIMEOUT` (`0x1400`) | none | 0x04 find-watch timer fired (ISR); app_task stops the vibration and sends 0x31 reason 0x01 |
| app_protocol | `EVT_MEASURE_TICK` (`0x1500`) | none | 0x11 1 Hz measurement tick timer fired (ISR); app_task pushes the realtime HR / SpO2 key |

### Subscribe

| Module | Subscribed event | Callback | Purpose |
| --- | --- | --- | --- |
| app_protocol | `EVT_BLE_CONN_PARAM` (`0x0102`) | `on_ble_conn_param` | Cache the latest parameters for L2 conn-param replies |
| app_protocol | `EVT_BLE_CONNECTED` (`0x0100`) | `on_ble_connected` (sport) | Mark the link up so the 0x61 minute push can run |
| app_protocol | `EVT_BLE_DISCONNECTED` (`0x0101`) | `on_ble_disconnected` (conn param) | Clear the cached parameters |
| app_protocol | `EVT_BLE_DISCONNECTED` (`0x0101`) | `on_ble_disconnected` (sport) | Discard the sport sync session and reset the read cursor |
| app_protocol | `EVT_BLE_DISCONNECTED` (`0x0101`) | `on_ble_disconnected` (xfer) | Abort the file transfer and reset it on the L2 task |
| app_protocol | `EVT_BLE_DISCONNECTED` (`0x0101`) | `on_ble_disconnected` (debug) | Stop the 0x17 stream and drop the partial batch |
| app_protocol | `EVT_POWER_VOLTAGE_RSP` (`0x0B03`) | `on_power_voltage_response` | Answer the factory voltage query |
| app_protocol | `EVT_VOICE_PROMPT_RSP` (`0x0B05`) | `on_voice_prompt_response` | Answer the factory voice-prompt query |
| app_protocol | `EVT_GOD_SYSTEM_CONFIG_UPDATE_DONE` (`0x0D01`) | `on_god_done` | Free the session buffer and report the result to the phone |
| app_protocol | `EVT_HEALTH_DATA_RSP` (`0x1101`) | `on_health_data_rsp` | Build the sport-sync pages |
| app_protocol | `EVT_HEALTH_SYNC_TIMEOUT` (`0x1103`) | `on_sync_timeout_event` | Abandon a 0x42 wait-ACK session after the protocol timeout |
| app_protocol | `EVT_TIME_TICK_1MIN` (`0x0304`) | `on_time_tick_1min` (sport) | Push the 0x61 today aggregate while connected |
| app_protocol | `EVT_IMU_SAMPLE` (`0x1200`) | `on_imu_sample` | Fill the 0x17 20-sample window / stream batch |
| app_protocol | `EVT_NOTIFY_FIND_WATCH_TIMEOUT` (`0x1400`) | `on_find_watch_timeout` | Stop the find-watch vibration and send 0x31 on timeout |
| app_protocol | `EVT_MEASURE_TICK` (`0x1500`) | `on_measure_tick` | Push 0x06 / 0x10 / 0x29 realtime heart rate or SpO2 while a measurement is active |
| app_protocol | `EVT_WORKOUT_UPDATED` (`0x0504`) | `on_workout_updated` | Push the 0x11 0x63 live frame |
| app_protocol | `EVT_WORKOUT_SAVED` (`0x0506`) | `on_workout_saved` | Send the 0x11 0x64 end report |
| app_protocol | `EVT_BLE_DISCONNECTED` (`0x0101`) | `on_ble_disconnected` (workout) | Drop the live-data subscription |

## app_health

Step collection, persistence, and daily aggregation. The worker only starts
after both `EVT_TIME_SYNCED` and `EVT_USER_BOUND` have been seen. It stops on a
low battery and starts again once `EVT_POWER_LEVEL` reaches 25%.

### Publish

| Module | Published event | Payload | Publish timing |
| --- | --- | --- | --- |
| app_health | `EVT_HEALTH_STEPS_UPDATED` (`0x0500`) | `uint32_t` steps | On worker start, after each 15-minute TSDB append, on a day change and when an unbind discards the totals; steady-state updates are limited to 1 Hz |
| app_health | `EVT_HEALTH_HR_UPDATED` (`0x0501`) | `uint8_t` bpm, 0 when no valid result | Any health state change: HR value, wear state, reading status, sensor state |
| app_health | `EVT_HEALTH_SPO2_UPDATED` (`0x0502`) | `uint8_t` percent | SpO2 spot measurement produced a new percentage |
| app_health | `EVT_HEALTH_ALERT` (`0x0503`) | `uint8_t[3]`: `[0]` 0x02 setting key (0x41 HR / 0x51 SpO2), `[1]` 1 = high / 0 = low, `[2]` measured value | HR or SpO2 reading crosses an enabled alert threshold inside its configured time window |
| app_health | `EVT_WORKOUT_UPDATED` (`0x0504`) | `uint8_t` `APP_WORKOUT_CHANGE_*` bits; read via `app_workout_get()` | Session state, metrics, candidate or settings changed; 1 Hz while a session runs |
| app_health | `EVT_WORKOUT_ENDED` (`0x0505`) | `app_workout_end_t` (20 B) | A session finished, before its summary is stored |
| app_health | `EVT_WORKOUT_SAVED` (`0x0506`) | `app_workout_end_t` (20 B), `saved` = 1 when stored | After the ended session was stored, or dropped for being under 10 s |
| app_health | `EVT_HEALTH_SLEEP_UPDATED` (`0x0507`) | `uint8_t` 1 = asleep now; read via `app_health_sleep_today()` | Falling asleep or waking up, sleep records stored, local day change, history hidden by an unbind |
| app_health | `EVT_HEALTH_DATA_RSP` (`0x1101`) | 28 bytes: `[0]` op, `[1:2]` status `int16`, `[3:6]` count `uint32`, `[7]` data length, `[8:25]` record, or today `[8:11]` steps / `[12:15]` distance / `[16:19]` calories / `[20:21]` active minutes / `[22]` HR bpm / `[23:26]` HR ts | Answering `EVT_HEALTH_DATA_REQ` |
| app_health | `EVT_IMU_SAMPLE` (`0x1200`) | `int16_t[6]` accel x/y/z (512 LSB/g), gyro x/y/z (8.75 mdps/LSB) | Once per drained gsensor sample while the health worker is running; gyro axes are zero on the 3-axis SC7A20-A board |

### Subscribe

| Module | Subscribed event | Callback | Purpose |
| --- | --- | --- | --- |
| app_health | `EVT_TIME_SYNCED` (`0x0300`) | `on_evt_time_synced` | Mark time as usable, rebuild today's totals if the day moved, and try to start the worker |
| app_health | `EVT_USER_BOUND` (`0x0A00`) | `on_evt_user_bound` | Mark the user as bound and try to start the worker |
| app_health | `EVT_USER_UNBOUND` (`0x0A01`) | `on_evt_user_unbound` | Stop the worker (discard), clear today's total, hide stored activity and reset the body profile |
| app_health | `EVT_POWER_LOW` (`0x0201`) | `on_evt_power_low` | Flush, stop the worker, and suspend HR measurement |
| app_health | `EVT_POWER_LEVEL` (`0x0200`) | `on_evt_power_level` | Resume both once the battery has recovered |
| app_health | `EVT_TIME_TICK_15MIN` (`0x0302`) | `on_evt_time_tick_15min` | Advance the 15-minute bucket using the boundary time in the payload |
| app_health | `EVT_TIME_TICK_1MIN` (`0x0304`) | `on_evt_time_tick_1min` | Close the minute activity window, update today's active minutes, retry a refused worker start and follow a day change |
| app_health | `EVT_TIME_DAY_CHANGED` (`0x0303`) | `on_evt_time_day_changed` | Restart the day's cumulative total |
| app_health | `EVT_HEALTH_MEASURE_REQ` (`0x0B01`) | `on_evt_health_measure_req` | Start/stop the heart-rate service |
| app_health | `EVT_HEALTH_DATA_REQ` (`0x1100`) | `on_health_data_req` | Serve multi-domain history records / today's rollup over the bus |
| app_health | `EVT_WORKOUT_ENDED` (`0x0505`) | `on_workout_ended` | Store the summary outside the caller's thread |

## app_media

Audio hub: A2DP sink, AVRCP actions, voice prompts, and mic arbitration. Media
state and metadata are published by the AVRCP layer in `app_bluetooth`; this
module owns the audio side.

### Publish

| Module | Published event | Payload | Publish timing |
| --- | --- | --- | --- |
| app_media | `EVT_VOICE_PROMPT_RSP` (`0x0B05`) | `uint8_t` 1 = accepted, 0 = failed | Answering `EVT_VOICE_PROMPT_REQ` |

### Subscribe

| Module | Subscribed event | Callback | Purpose |
| --- | --- | --- | --- |
| app_media | `EVT_AUDIO_READY` (`0x1000`) | `on_audio_ready` | Bring the audio plugin up |
| app_media | `EVT_RECORD_STARTED` (`0x0C02`) | `on_record_state` | Mark the mic as owned by recording |
| app_media | `EVT_RECORD_STOPPED` (`0x0C03`) | `on_record_state` | Release the mic ownership flag |
| app_media | `EVT_VOICE_PROMPT_REQ` (`0x0B04`) | `on_voice_prompt_request` | Play the prompt and publish the response |

## app_phone

Call-state facade over the HFP events. Keeps a local `app_phone_state_t` for
board-level consumers.

### Publish

None (the HFP layer in `app_bluetooth` publishes the `0x0700` range).

### Subscribe

| Module | Subscribed event | Callback | Purpose |
| --- | --- | --- | --- |
| app_phone | `EVT_PHONE_STATE_CHANGED` (`0x0700`) | `on_phone_state` | Cache the call state in `app_phone_state_t` |

## app_notify

Skeleton. `EVT_NOTIFY_NEW` / `EVT_NOTIFY_REMOVED` / `EVT_NOTIFY_CLEARED`
(`0x0800`-`0x0802`) are defined but nothing publishes or subscribes yet; the
ANCS work is still a TODO in `app_notify.c`.

### Publish

| Module | Published event | Payload | Publish timing |
| --- | --- | --- | --- |
| app_notify | `EVT_NOTIFY_NEW` (`0x0800`) | `uint32_t` id | Not implemented |
| app_notify | `EVT_NOTIFY_REMOVED` (`0x0801`) | `uint32_t` id | Not implemented |
| app_notify | `EVT_NOTIFY_CLEARED` (`0x0802`) | none | Not implemented |

### Subscribe

None.

## app_ota

Part of the `app_bluetooth` module (`app_bluetooth/app_ota/`). It has no
`app_module_t` and is not registered in `app_modules.c`; the BLE GAP layer
calls `app_ota_glue_link_connected()` directly, and the protocol layer calls
`app_ota_get_img_version()`. The `0x900` id range stays reserved for a future
OTA event.

### Publish

None.

### Subscribe

None.

## app_display

GUI server bring-up and display hot-plug. It publishes nothing on the app bus;
the old `EVT_DISPLAY_*` ids were dropped, and `0x0B00`-`0x0B05` now belong to
the on-demand request range above.

### Publish

None.

### Subscribe

| Module | Subscribed event | Callback | Purpose |
| --- | --- | --- | --- |
| app_display | `EVT_KWS_WAKE` (`0x0E00`) | `on_kws_wake` | Post `GUI_EVENT_DISPLAY_ON` so voice wake follows the normal screen-on path |

## app_haptic

### Publish

None.

### Subscribe

| Module | Subscribed event | Callback | Purpose |
| --- | --- | --- | --- |
| app_haptic | `EVT_HAPTIC_REQUEST` (`0x0B00`) | `on_haptic_request` | Start/stop/pulse the motor, with UI-profile throttling |
| app_haptic | `EVT_HEALTH_ALERT` (`0x0503`) | `on_health_alert` | Short popup vibration when HR/SpO2 crosses an enabled alert threshold |

## app_record

Mic capture for the phone. Owns the recording state machine and the audio
track lifetime.

### Publish

| Module | Published event | Payload | Publish timing |
| --- | --- | --- | --- |
| app_record | `EVT_RECORD_STARTED` (`0x0C02`) | none | Audio track started successfully |
| app_record | `EVT_RECORD_STOPPED` (`0x0C03`) | `uint8_t` reason (0 completed, 1 cancelled by phone, 2 audio error, 3 transport error, 4 request rejected) | Track released, after the final phone notification |

### Subscribe

| Module | Subscribed event | Callback | Purpose |
| --- | --- | --- | --- |
| app_record | `EVT_RECORD_START_REQ` (`0x0C00`) | `on_record_start_req` | Start capture |
| app_record | `EVT_RECORD_STOP_REQ` (`0x0C01`) | `on_record_stop_req` | Stop capture with the requested reason |
| app_record | `EVT_AUDIO_READY` (`0x1000`) | `on_audio_ready` | Attach to the audio subsystem |

## app_kws

Wake-word engine. Runs its own worker and only uses the bus for lifecycle and
mute gating.

### Publish

| Module | Published event | Payload | Publish timing |
| --- | --- | --- | --- |
| app_kws | `EVT_KWS_WAKE` (`0x0E00`) | `uint8_t` score percent | Wake word detected, cooldown-gated |

### Subscribe

| Module | Subscribed event | Callback | Purpose |
| --- | --- | --- | --- |
| app_kws | `EVT_PHONE_STATE_CHANGED` (`0x0700`) | `on_phone_state` | Suspend during incoming/outgoing/active calls, resume when idle |
| app_kws | `EVT_AUDIO_READY` (`0x1000`) | `on_audio_ready` | Start the inference worker |

## app_vad

Hardware voice-activity detector.

### Publish

| Module | Published event | Payload | Publish timing |
| --- | --- | --- | --- |
| app_vad | `EVT_VAD_ACTIVITY` (`0x0F00`) | `uint8_t` 0 = idle, 1 = voice | VAD engine event; no subscriber today |

### Subscribe

| Module | Subscribed event | Callback | Purpose |
| --- | --- | --- | --- |
| app_vad | `EVT_AUDIO_READY` (`0x1000`) | `on_audio_ready` | Start the VAD engine |

## app_god

Privileged system-configuration writes. Runs the flash write on its own task;
the protocol layer frees the buffer after DONE.

### Publish

| Module | Published event | Payload | Publish timing |
| --- | --- | --- | --- |
| app_god | `EVT_GOD_SYSTEM_CONFIG_UPDATE_DONE` (`0x0D01`) | `[const uint8_t *buf][uint8_t status]` | After the image was validated and written (or rejected) |

### Subscribe

| Module | Subscribed event | Callback | Purpose |
| --- | --- | --- | --- |
| app_god | `EVT_GOD_SYSTEM_CONFIG_UPDATE_END` (`0x0D00`) | `on_god_cmd` | Take ownership of the received image and start the write |

## UI bridge (port/ui/sysval/app_ui_sysval.c)

Registered as the `ui_sysval` module. Publishes nothing on the app bus; it
republishes every event below onto HoneyGUI's sysval bus.

### Publish

None.

### Subscribe

| Module | Subscribed event | Callback | Purpose |
| --- | --- | --- | --- |
| ui_sysval | `EVT_POWER_LEVEL` (`0x0200`) | `on_power_level` | Battery level key |
| ui_sysval | `EVT_POWER_CHARGING` (`0x0202`) | `on_power_charging` | Charging key |
| ui_sysval | `EVT_HEALTH_STEPS_UPDATED` (`0x0500`) | `on_health_updated` | Steps/distance/calories keys |
| ui_sysval | `EVT_HEALTH_HR_UPDATED` (`0x0501`) | `on_health_hr_updated` | Re-reads and publishes heart-rate, wearing, reading-status and sensor-state keys |
| ui_sysval | `EVT_HEALTH_SPO2_UPDATED` (`0x0502`) | `on_health_spo2_updated` | Re-reads and publishes the SpO2 value and status keys |
| ui_sysval | `EVT_HEALTH_SLEEP_UPDATED` (`0x0507`) | `on_health_sleep_updated` | `health/sleep/deep`, `light` and `summary_complete` keys |
| ui_sysval | `EVT_WORKOUT_UPDATED` (`0x0504`) | `on_workout_updated` | `workout/*` keys |
| ui_sysval | `EVT_BLE_CONNECTED` (`0x0100`) | `on_ble_connected` | Connectivity key |
| ui_sysval | `EVT_BLE_DISCONNECTED` (`0x0101`) | `on_ble_disconnected` | Connectivity key |
| ui_sysval | `EVT_MEDIA_STATE_CHANGED` (`0x0600`) | `on_media_state` | Playback state key |
| ui_sysval | `EVT_MEDIA_METADATA` (`0x0601`) | `on_media_metadata` | Title/artist keys |
| ui_sysval | `EVT_MEDIA_VOLUME_CHANGED` (`0x0602`) | `on_media_volume` | Music volume key |
| ui_sysval | `EVT_PHONE_STATE_CHANGED` (`0x0700`) | `on_phone_state` | Call state key |
| ui_sysval | `EVT_PHONE_NUMBER_CHANGED` (`0x0702`) | `on_phone_number` | Caller number key |
| ui_sysval | `EVT_PHONE_MUTED_CHANGED` (`0x0703`) | `on_phone_muted` | Mute key |
| ui_sysval | `EVT_PHONE_ROUTE_CHANGED` (`0x0704`) | `on_phone_route` | Audio route key |

## Unwired ids

Defined in `app_event_defs.h` but with no publisher and/or no subscriber today:

| Event | Status |
| --- | --- |
| `EVT_SETTING_CHANGED` (`0x0400`) | published by app_setting, subscribed by app_protocol and ui_sysval |
| `EVT_NOTIFY_NEW` / `EVT_NOTIFY_REMOVED` / `EVT_NOTIFY_CLEARED` (`0x0800`-`0x0802`) | no publisher, no subscriber |
| `EVT_PHONE_RING` (`0x0701`) | published, no subscriber |
| `EVT_VAD_ACTIVITY` (`0x0F00`) | published, no subscriber |
