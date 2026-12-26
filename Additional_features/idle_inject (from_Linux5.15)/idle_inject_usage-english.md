# CPU Idle Injection User Guide

## English

### Overview
The idle injection feature allows you to force CPUs to spend a percentage of time in idle states, reducing heat and power consumption. It is controlled via sysfs and thermal triggers.

### Prerequisites
- Kernel built with `CONFIG_IDLE_INJECT=y` and `CONFIG_CPU_IDLE_THERMAL=y`.
- Root privileges.

### Sysfs Interface
All controls are under `/sys/kernel/idle_cooling/`.

| File | Description | Values |
|------|-------------|--------|
| `temp_high` | Temperature to start injection (milliCelsius) | integer |
| `temp_low` | Temperature to stop injection (milliCelsius) | integer |
| `check_ms` | Polling interval (ms) | ≥100 |
| `inject_little` | Maximum injection % for little cluster | 0–100 |
| `inject_big` | Maximum injection % for big cluster | 0–100 |
| `auto_control` | Enable automatic thermal control | 0/1 |
| `reset_defaults` | Reset to default values | write 1 |
| `progressive_control` | 1 = linear scaling, 0 = binary on/off | 0/1 |
| `screen_aware` | 1 = pause when screen on (active use), 0 = ignore screen | 0/1 |
| `load_threshold` | Load % above which injection is reduced (0-100) | 0-100 |
| `little/idle_duration_us` | Idle duration (µs) for little cluster | read/write; 0 = dynamic |
| `big/idle_duration_us` | Idle duration (µs) for big cluster | read/write; 0 = dynamic |

### Quick Start

1. Check current settings:
   ```bash
   cat /sys/kernel/idle_cooling/little/idle_duration_us
   cat /sys/kernel/idle_cooling/temp_high
   ```

2. Manually set injection percentage (auto_control=0):
   ```bash
   echo 0 > /sys/kernel/idle_cooling/auto_control
   echo 30 > /sys/kernel/idle_cooling/inject_little
   echo 20 > /sys/kernel/idle_cooling/inject_big
   ```

3. Enable auto-control with thresholds:
   ```bash
   echo 55000 > /sys/kernel/idle_cooling/temp_high
   echo 45000 > /sys/kernel/idle_cooling/temp_low
   echo 1 > /sys/kernel/idle_cooling/auto_control
   ```

4. Enable progressive control and screen awareness (default):
   ```bash
   echo 1 > /sys/kernel/idle_cooling/progressive_control
   echo 1 > /sys/kernel/idle_cooling/screen_aware
   ```

5. Adjust load threshold (e.g., reduce injection when load > 60%):
   ```bash
   echo 60 > /sys/kernel/idle_cooling/load_threshold
   ```

6. Adjust idle duration manually:
   ```bash
   echo 100000 > /sys/kernel/idle_cooling/little/idle_duration_us   # 100ms
   ```

7. Reset all to defaults:
   ```bash
   echo 1 > /sys/kernel/idle_cooling/reset_defaults
   ```

### Monitoring
- Check CPU usage: `top | grep idle_inject`
- Check idle state stats: `cat /sys/devices/system/cpu/cpu*/cpuidle/state*/usage`
- Check current cooling state: `cat /sys/class/thermal/cooling_device*/cur_state`

### Performance Mode
The driver automatically enters a "performance mode" when system `load_exceeds` load_threshold. In this mode, the injection percentage is linearly reducedto minimise impact on interactive tasks. Combined with `screen_aware` , this ensures smooth user experience during active use.

### Kernel API (for developers)
- `play_idle_precise(duration_ns, latency_ns)` – inject idle in current task context.
- `idle_inject_register(cpumask)` – create injection device.
- `idle_inject_start/stop` – control injection.

See kernel documentation for details.
