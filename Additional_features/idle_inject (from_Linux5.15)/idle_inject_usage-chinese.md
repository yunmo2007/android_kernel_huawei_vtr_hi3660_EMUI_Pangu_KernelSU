# CPU Idle Injection 用户引导

## 中文

### 概述
空闲注入功能允许您强制 CPU 在一定时间比例内进入空闲状态，从而降低发热和功耗。通过 sysfs 和温度触发控制。

### 前提条件
- 内核编译时启用 `CONFIG_IDLE_INJECT=y` 和 `CONFIG_CPU_IDLE_THERMAL=y`。
- root 权限。

### Sysfs 接口
所有控制项位于 `/sys/kernel/idle_cooling/` 下。

| 文件 | 说明 | 取值 |
|------|------|------|
| `temp_high` | 开始注入的温度（毫摄氏度） | 整数 |
| `temp_low` | 停止注入的温度（毫摄氏度） | 整数 |
| `check_ms` | 温度轮询间隔（毫秒） | ≥100 |
| `inject_little` | 小核最大注入百分比 | 0–100 |
| `inject_big` | 大核最大注入百分比 | 0–100 |
| `auto_control` | 启用自动温控 | 0/1 |
| `reset_defaults` | 重置为默认值 | 写 1 |
| `progressive_control` | 1=线性渐变，0=二值开关 | 0/1 |
| `screen_aware` | 1=亮屏暂停注入，0=忽略屏幕 | 0/1 |
| `load_threshold` | 负载百分比阈值（超过则降低注入） | 0-100 |
| `little/idle_duration_us` | 小核空闲时长（微秒） | 读写；0=动态 |
| `big/idle_duration_us` | 大核空闲时长（微秒） | 读写；0=动态 |

### 快速开始

1. 查看当前设置：
   ```bash
   cat /sys/kernel/idle_cooling/little/idle_duration_us
   cat /sys/kernel/idle_cooling/temp_high
   ```

2. 手动设置注入百分比（auto_control=0）：
   ```bash
   echo 0 > /sys/kernel/idle_cooling/auto_control
   echo 30 > /sys/kernel/idle_cooling/inject_little
   echo 20 > /sys/kernel/idle_cooling/inject_big
   ```

3. 启用自动控制并设置阈值：
   ```bash
   echo 55000 > /sys/kernel/idle_cooling/temp_high
   echo 45000 > /sys/kernel/idle_cooling/temp_low
   echo 1 > /sys/kernel/idle_cooling/auto_control
   ```

4. 启用渐进式控制和屏幕感知（默认）：
   ```bash
   echo 1 > /sys/kernel/idle_cooling/progressive_control
   echo 1 > /sys/kernel/idle_cooling/screen_aware
   ```

5. 调整负载阈值（例如，负载 > 60% 时减少注入）：
   ```bash
   echo 60 > /sys/kernel/idle_cooling/load_threshold
   ```

6. 手动调节空闲时长：
   ```bash
   echo 100000 > /sys/kernel/idle_cooling/little/idle_duration_us   # 100毫秒
   ```

7. 重置所有为默认值：
   ```bash
   echo 1 > /sys/kernel/idle_cooling/reset_defaults
   ```

### 监控
- 查看 CPU 占用：`top | grep idle_inject`
- 查看空闲状态统计：`cat /sys/devices/system/cpu/cpu*/cpuidle/state*/usage`
- 查看当前冷却状态：`cat /sys/class/thermal/cooling_device*/cur_state`

### 性能模式
当系统负载超过 `load_threshold` 时，驱动自动进入“性能模式”，逐步降低注入百分比，以减少对交互任务的影响。配合 `screen_aware` 功能，可在亮屏时完全暂停注入，确保用户体验流畅。

### 内核 API（开发者）
- `play_idle_precise(duration_ns, latency_ns)` – 在当前任务上下文注入空闲。
- `idle_inject_register(cpumask)` – 创建注入设备。
- `idle_inject_start/stop` – 控制注入。

详细请参阅内核文档。
