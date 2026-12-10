# app_bluetooth

BLE stack glue of the watch project, kept in the same shape as its current
tree minus classic Bluetooth and audio:

```
app_bt_task.c/.h            BT task entry, defines app_bluetooth_module
app_ble/app_ble_gap_cb.*    LE callbacks
app_ble/app_ble_gap_init.*  device name / appearance / advertising parameters
app_ble/app_ble_gap_msg.*   GAP message handling, starts the advertisement
app_ble/app_ble_profile_init.*  GATT services (stub on the RTL8762D for now)
app_ble/private_service/    ctrl / stream / nordic UART services
app_ble_ctrl.c/.h           protocol transport over the ctrl service
app_ble_nus.c/.h            Nordic UART service glue
```

Dropped for the RTL8762D (no classic Bluetooth, no audio):

- `app_br_edr/`
- `app_a2dp.*`, `app_avrcp.*`, `app_hfp.*`, `app_spp.*`, `app_pan.*`,
  `app_spp_capture.*`
- the `CONFIG_RTK_BT_BREDR` branches of `app_bt_task.c`

## Status on the RTL8762D

- `app_bt_task.c`, `app_ble_gap_cb/init/msg` are ported: the board advertises
  as `WB-8762D` and re-advertises after a disconnect.
- `app_ble_profile_init.c` is a stub: the watch registers services through the
  RTL87x3G `gatt_svc` framework while the RTL8762D SDK uses `profile_server`,
  so `app_ble_ctrl` / `app_ble_nus` / OTA services still need that port.

## Mapping to the RTL8762D SDK

| watch (RTL87x3G) | RTL8762D SDK |
| --- | --- |
| `gap.h`, `gap_le.h`, `gap_conn_le.h`, `bt_types.h` | `inc/bluetooth/gap/` (same family, same names) |
| `profile_server_ext.h`, `bt_gatt_svc.h` | `inc/bluetooth/profile/profile_server.h`, `inc/bluetooth/profile/gatt.h` |
| `app_ble_gap_msg.h` IO message flow | `inc/app/app_msg.h`; `sdk/src/sample/ble_peripheral/app_task.c` |
