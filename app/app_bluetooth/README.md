# app_bluetooth

BLE stack glue, carried over from the RTL87x3G watch project and kept in the
same shape as its current tree:

- `app_core/`               - application glue (`app_ble_ctrl`, `app_ble_nus`)
- `app_ble/`                - GAP callbacks and profile init (`app_ble_gap_*`,
                               `app_ble_profile_init`) plus `app_ble_adv.c`,
                               the RTL8762D bring-up module that is already
                               built (GAP init + connectable advertisement)
- `app_ble/private_service/` - vendor services (`app_ble_ctrl_service`,
                               `app_ble_stream_service`,
                               `app_ble_nordic_uart_service`)

The RTL8762D has no classic Bluetooth and no audio path, so these parts of the
watch tree were dropped:

- `app_br_edr/` (classic BT GAP / link)
- `app_core/app_{a2dp,avrcp,hfp,pan,spp,spp_capture,bt_task}.*`

Everything builds only with `-DWRISTBAND_WITH_BT=ON`; it does not compile
against the RTL8762D SDK yet.

## Mapping to the RTL8762D SDK

The watch sources include RTL87x3G stack headers. Where they differ, the
RTL8762D SDK is the reference:

| watch (RTL87x3G) | RTL8762D SDK |
| --- | --- |
| `gap.h`, `gap_le.h`, `gap_conn_le.h`, `bt_types.h` | `inc/bluetooth/gap/` (same family, same names) |
| `profile_server_ext.h`, `bt_gatt_svc.h` | `inc/bluetooth/profile/profile_server.h`, `inc/bluetooth/profile/gatt.h` |
| `app_ble_gap_msg.h` (`T_IO_MSG` + task queue) | `inc/app/app_msg.h`; the canonical task loop is `sdk/src/sample/ble_peripheral/app_task.c` |
| `app_bt_task.h` | dropped with the classic BT half |

## Enabling the port

1. Re-target `app_ble/app_ble_gap_*.c` and `app_ble/app_ble_profile_init.c` at
   the RTL8762D GAP/profile API above, following
   `sdk/src/sample/ble_peripheral/`.
2. Add the vendor services (`app_ble/private_service/`) to the profile server
   table.
3. Wire the transport into `honey_protocol` (send/receive callbacks) and turn on
   `-DWRISTBAND_WITH_BT=ON` together with `app_protocol`.
