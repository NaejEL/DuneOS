# netref

A stock ESP-IDF project that prints the internal free memory and largest block at five points
(boot, after `esp_netif_init`, after `esp_wifi_init`, with the link up, after stop and deinit),
once for the station path and once for the soft-AP path, each in its own firmware. The station
joins the open network `net-ram-peer` and the soft-AP is the open `net-ram-ref`: no password and
no saved network. The figures go in the "DuneOS against stock ESP-IDF" table of
`project/net-ram-ledger.md`.

The console goes to the chip's USB-Serial/JTAG where it has one (the CardPuter) and to the UART
otherwise (the Core), set by `console_defaults`.

The two stacks differ in code, not in tuning. `netref.py` takes the `CONFIG_ESP_WIFI_*` lines of
`sdkconfig.defaults` and of the board's generated `boards/<board>/sdkconfig.board`. The lwIP values are in
`tools/netref/sdkconfig.defaults`, under ESP-IDF's names: DuneOS's own lwIP has no Kconfig of ESP-IDF's.
Run `python3 tools/dbt.py bspgen <board>` first if the board's fragment is absent.

```text
python3 tools/netref/netref.py --board m5stack-cardputer --port /dev/ttyACM0
python3 tools/netref/netref.py --board m5stack-core --port /dev/ttyUSB0 --mode sta
python3 tools/netref/netref.py --board m5stack-core --build-only
```

`netref.py` builds with the ESP-IDF that `dbt` finds, in a scratch directory next to the checkout
(`../_tmp/wt/netref-<board>-<mode>`, or `--build-root`; never `/tmp`), flashes, reads the `NETREF`
lines from the port and prints them. It overwrites the board's flash: reflash DuneOS afterwards.

The flash goes through the reset flags `dbt` uses for the port: on a USB-Serial/JTAG chip (the
CardPuter) esptool ends with `--after watchdog-reset`, because its default hard reset can leave the
chip in its ROM loader with USB protocol errors until it is reset by hand. If a board stays in the
loader anyway, press its reset button; `docs/dev/build-and-flash.md` has the recovery.
