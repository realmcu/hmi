# RTL8762D wristband app-layer event contract

> Verified against the code on 2026-12-18. The code is the source of truth:
> re-derive these tables with
> `rg -n 'app_event_publish(_isr)?\(' app --glob '*.c'` and
> `rg -n 'app_event_subscribe\(' app --glob '*.c'`.
> Event ids live in `app_core/app_event_defs.h`; shared payload values live in
> `app_core/app_event_values.h`.

## Bus basics

- One dispatcher task (`app_task`). `app_event_publish()` copies the payload
  into a fixed 32-byte queue slot and returns; every subscriber callback runs
  serially on `app_task`, so callbacks must not block.
- Payloads are scalars or documented fixed byte layouts. Nothing larger than
  32 bytes goes through the bus; consumers read big data through getters on the
  owning module.
- Event id ranges used on this product: `0x100` BLE, `0x200` power, `0x300`
  time, `0x400` setting, `0x500` health, `0xA00` user bind, `0xB00` on-demand
  requests, `0x1100` health data service, `0x1200` IMU,
  `0x1300` device control.
  The watch ranges `0x600` media, `0x700` phone, `0x800` notify, `0x900` OTA,
  `0xC00` record, `0xE00` KWS, `0xF00` VAD and `0x1000` audio are unused on
  this BLE-only, screenless, audio-less product.

## app_period

Owns the wall-clock boundary events off the POSIX RTC (`/dev/rtc0`). The POSIX
port delivers the 1 Hz update callback from an OS timer task, so both events
are published from task context.

### Publish

| Event | Payload | Publish timing |
| --- | --- | --- |
| `EVT_TIME_DAY_CHANGED` (`0x0303`) | `uint32_t` boundary wall clock sec | RTC update callback detects a day crossing; before the 15-minute tick at midnight |
| `EVT_TIME_TICK_15MIN` (`0x0302`) | `uint32_t` boundary wall clock sec | RTC update callback detects a 15-minute crossing (:00/:15/:30/:45) |

### Subscribe

None.

## app_power

Battery percentage, charger state, low-battery edge and on-demand voltage.
The 1 s poll runs in the OS timer task, so the cache is protected by `os_lock`.

### Publish

| Event | Payload | Publish timing |
| --- | --- | --- |
| `EVT_POWER_LEVEL` (`0x0200`) | `uint8_t` percent | Poll detects a changed percentage |
| `EVT_POWER_LOW` (`0x0201`) | none | Edge into `<= 20%` |
| `EVT_POWER_CHARGING` (`0x0202`) | `uint8_t` 0 = discharging, 1 = charging | Debounced charger-state change |
| `EVT_POWER_VOLTAGE_RSP` (`0x0B03`) | `int16_t` millivolts | Answering `EVT_POWER_VOLTAGE_REQ` |

The initial battery/charging sample is seeded in `init()` without broadcasting;
consumers read it with the `app_power_get_*()` getters.

### Subscribe

| Event | Callback | Purpose |
| --- | --- | --- |
| `EVT_POWER_VOLTAGE_REQ` (`0x0B02`) | `on_power_voltage_req` | Answer the L2 factory voltage query |

## app_setting

Persistent user settings shared by the protocol layer: language and display
format are stored in the FlashDB env KVDB and loaded on first access.

### Publish

| Event | Payload | Publish timing |
| --- | --- | --- |
| `EVT_SETTING_CHANGED` (`0x0400`) | `uint8_t` setting key id (`APP_SETTING_ID_*`) | A setting was successfully changed and persisted |

### Subscribe

None.

## app_health

Pedometer, heart rate, six-axis IMU and double-tap virtual key.
`app_health.c` is the lifecycle/wiring layer; `health_worker.c` is the private
acquisition task (LSM6DSO + double-tap + HealthAlgorithm pedometer),
`health_hrm.c` drives the VC930x on I2C1 (`P1_0/P1_1`, address `0x33`, INT
`P0_1`) with the RC06 algorithm, `health_db.c` owns the pedo TSDB and sync
watermark, and `health_imu.c` is the LSM6DSO transport.

The pedometer algorithm is armed only after BOTH `EVT_TIME_SYNCED` and
`EVT_USER_BOUND`; the raw IMU/tap path always runs.

### Publish

| Event | Payload | Publish timing |
| --- | --- | --- |
| `EVT_IMU_SAMPLE` (`0x1200`) | `int16_t[6]`: accel x,y,z (512 LSB/g), gyro x,y,z (8.75 mdps/LSB) | Once per new 26 Hz accelerometer frame |
| `EVT_IMU_TAP` (`0x1201`) | `uint8_t`: 1 = impact, 2 = double tap | Double-tap classifier transition |
| `EVT_HEALTH_STEPS_UPDATED` (`0x0500`) | `uint32_t` steps | On arm/reset, max 1 Hz during activity, after each 15-minute flush, on day rollover |
| `EVT_HEALTH_HR_UPDATED` (`0x0501`) | `uint8_t` bpm | HR spot reports a changed valid value |
| `EVT_HEALTH_DATA_RSP` (`0x1101`) | `uint8_t[26]` | Answering `EVT_HEALTH_DATA_REQ` |

### Subscribe

| Event | Callback | Purpose |
| --- | --- | --- |
| `EVT_TIME_SYNCED` (`0x0300`) | `on_evt_time_synced` | Mark wall clock usable and try to arm pedometer |
| `EVT_USER_BOUND` (`0x0A00`) | `on_evt_user_bound` | Mark user bound and try to arm pedometer |
| `EVT_USER_UNBOUND` (`0x0A01`) | `on_evt_user_unbound` | Disarm pedometer and zero today's rollup |
| `EVT_TIME_TICK_15MIN` (`0x0302`) | `on_evt_time_tick_15min` | Flush the closed 15-minute bucket |
| `EVT_TIME_DAY_CHANGED` (`0x0303`) | `on_evt_time_day_changed` | Zero today's running totals |
| `EVT_POWER_LOW` (`0x0201`) | `on_evt_power_low` | Flush + stop worker, suspend HR |
| `EVT_HEALTH_MEASURE_REQ` (`0x0B01`) | `on_evt_health_measure_req` | Start/stop VC930x heart-rate measurement |
| `EVT_HEALTH_DATA_REQ` (`0x1100`) | `on_health_data_req` | Serve history / today rollup from health_db / health_worker |

## app_haptic

### Publish

None.

### Subscribe

| Event | Callback | Purpose |
| --- | --- | --- |
| `EVT_HAPTIC_REQUEST` (`0x0B00`) | `on_haptic_request` | Start/stop/pulse `/dev/motor0` |

## app_bluetooth

### Publish

| Event | Payload | Publish timing |
| --- | --- | --- |
| `EVT_BLE_CONNECTED` (`0x0100`) | none | GAP LE connected |
| `EVT_BLE_DISCONNECTED` (`0x0101`) | none | GAP LE disconnected |
| `EVT_BLE_CONN_PARAM` (`0x0102`) | `uint16_t[4]`: interval (1.25 ms), latency, supervision timeout (10 ms), MTU | On connect, on successful conn-param update and on MTU update |

### Subscribe

None.

## app_protocol (watch_l2)

### Publish

| Event | Payload | Publish timing |
| --- | --- | --- |
| `EVT_TIME_SYNCED` (`0x0300`) | `uint32_t` wall clock sec | After RTC set succeeds |
| `EVT_USER_BOUND` (`0x0A00`) | none | Bind or login handshake succeeded |
| `EVT_USER_UNBOUND` (`0x0A01`) | none | Unbind succeeded and stored id deleted |
| `EVT_HAPTIC_REQUEST` (`0x0B00`) | `uint32_t` packed | Factory command |
| `EVT_POWER_VOLTAGE_REQ` (`0x0B02`) | none | Factory battery voltage query |
| `EVT_HEALTH_MEASURE_REQ` (`0x0B01`) | `uint8_t` (`EVT_HEALTH_REQ_*`) | Factory HR start/stop |
| `EVT_HEALTH_DATA_REQ` (`0x1100`) | `uint8_t` op (`EVT_HEALTH_OP_*`) | Sport sync / today request |
| `EVT_DEVICE_CONTROL_EXECUTE` (`0x1300`) | `uint8_t` action | Device-control delay timer expired |

### Subscribe

| Event | Callback | Purpose |
| --- | --- | --- |
| `EVT_BLE_CONN_PARAM` (`0x0102`) | conn_param | Cache latest parameters |
| `EVT_BLE_DISCONNECTED` (`0x0101`) | conn_param / sport / xfer / debug | Clear cache and abort in-flight sessions |
| `EVT_USER_BOUND` (`0x0A00`) | settings | Notify phone of device info, feature list and supported languages |
| `EVT_SETTING_CHANGED` (`0x0400`) | settings | Notify phone when language or display format changes |
| `EVT_POWER_VOLTAGE_RSP` (`0x0B03`) | factory | Answer the voltage query |
| `EVT_HEALTH_DATA_RSP` (`0x1101`) | sport | Build sport-sync pages |
| `EVT_IMU_SAMPLE` (`0x1200`) | debug | Fill the 0x17 6-axis ring buffer / stream |
| `EVT_DEVICE_CONTROL_EXECUTE` (`0x1300`) | settings | Reboot, power off or factory reset on app_task |

## Skeleton modules

`app_notify` (`EVT_NOTIFY_*`) remains a registered placeholder matching the
watch layout; it neither publishes nor subscribes yet.

## Single-sided ids

| Event | Status |
| --- | --- |
| `EVT_HEALTH_SPO2_UPDATED` | no publisher or subscriber (no validated SpO2 percentage algorithm yet) |
| `EVT_HEALTH_STEPS_UPDATED` / `EVT_HEALTH_HR_UPDATED` | published by health, no subscriber on this screenless product (no UI bridge) |
| `EVT_IMU_TAP` | published by health worker, no subscriber yet |
| `EVT_POWER_LEVEL` / `EVT_POWER_CHARGING` | published by power, no subscriber (no UI bridge on screenless band) |
| `EVT_NOTIFY_*` | skeleton `app_notify`; no publisher or subscriber yet |
