# HuaweiWMI for macOS

Companion kernel extension (`HuaweiWMI.kext`), CLI tool (`huawei-ctl`), and menu bar app (`HuaweiControl.app`) bringing `huawei-wmi` hardware controls to Huawei MateBook / Honor MagicBook laptops running macOS (OpenCore).

Tested on **Huawei MateBook D 16 (`MCLF-X`)**, macOS 26.7.1 Tahoe (OpenCore 1.0.8).

## Features
- **Performance mode (`Fn+P`)** — `POWER_UNLOCK` (`0x0E04` / `0x0F04`)
- **Battery charge threshold** — `BATTERY_THRESH` (`0x1103` / `0x1003`), e.g. `40–70%`, `40–80%`, `70–90%`, `0–100%`
- **Fn Lock toggle** — `FN_LOCK` (`0x0604` / `0x0704`) via dynamically discovered `WMxx` method (with `\GFRS`/`\SFRS` fallback)
- **Fan speed monitoring** — `FAN_SPEED_GET` (`0x0802`), dual-fan support (`fan0` / `fan1`)
- **Temperature sensors** — `TEMP_GET` (`0x0202`), CPU, Battery, VRM/NTC, Board, Chassis, TP0C, TP04
- **Automatic RU/EN localization** — follows macOS system language
- **Launch at Login toggle** — manages `~/Library/LaunchAgents/com.miendert.HuaweiControl.plist`

## Installation
1. Copy `HuaweiWMI.kext` to `EFI/OC/Kexts/` and add it under `Kernel -> Add` in `config.plist`.
2. Reboot.
3. Move `HuaweiControl.app` to `/Applications` and launch it (or use `huawei-ctl` from Terminal).

## CLI Usage
```bash
huawei-ctl status                  # all settings, fans & temperatures
huawei-ctl perf on|off|toggle|get  # performance mode (Fn+P)
huawei-ctl fnlock on|off|toggle    # Fn key mode
huawei-ctl battery 40 80           # set charge thresholds (or: battery off / get)
huawei-ctl fan                     # fan speeds (RPM)
huawei-ctl temp                    # temperature sensors (°C)
huawei-ctl raw 0x0604              # send raw 64-bit HWMI command
```


## Build from source
```bash
chmod +x build.sh
./build.sh
```