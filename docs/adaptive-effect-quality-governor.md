# Adaptive Effect Quality Governor

`AdaptiveEffectQualityGovernor` 是供 LÖVE 特效系统直接调用的 C++17 治理组件，用于处理低端设备降级后技能特效数量过少、关键信息难以辨认、帧时间和内存失去上限以及档位切换突变的问题。

## 设计边界

治理器只决定“这一帧允许创建多少特效、关键特效保留多少、视觉补偿参数如何平滑变化、内存账本是否允许分配”。它不会删除已经存在的粒子，也不会在档位变化时重建粒子池。已有特效按自身生命周期自然结束，因此降级过程只减少新增数量，不会出现整批特效消失。

组件是 header-only，不依赖 LÖVE 图形对象，可以在游戏的特效管理器、多个 `ParticleSystem` 或独立模拟中使用。接入 `ParticleSystem` 后，每个粒子系统持有一个治理器轨道，并把固定粒子槽与顶点缓冲的字节数计入内存账本。

## 质量档位

| 档位 | 普通数量比例 | 发射速率比例 | 关键特效保留 | 尺寸补偿 | 不透明下限 | 对比度增益 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `high` | 1.00 | 1.00 | 1.00 | 1.00 | 1.00 | 1.00 |
| `balanced` | 0.78 | 0.82 | 0.92 | 1.03 | 0.98 | 1.05 |
| `low` | 0.52 | 0.58 | 0.78 | 1.10 | 0.92 | 1.12 |
| `minimal` | 0.30 | 0.38 | 0.70 | 1.18 | 0.86 | 1.22 |

`key_skill` 角色使用 `keyRetention`，其他角色使用 `countScale`。降低普通特效预算时，关键技能仍保留较高比例，并通过更大的绘制尺寸、更高的透明度和对比度补偿数量减少。

## 帧时间与迟滞

自动模式每 `0.2` 秒计算最近 `0.75` 秒帧时间窗口的 P95、最大值和平均值。低端配置使用以下阈值：

- P95 达到 `14.6 ms` 并持续 `0.25 s`，下降一个档位。
- P95 降到 `10.8 ms` 以下且内存利用率低于压力比例，并持续 `4 s`，上升一个档位。
- 档位变化后设置 `0.5 s` 冷却时间，每次只移动一个档位。
- 处于两个阈值之间时保持当前档位，避免在临界点反复切换。

档位目标值变化后，所有连续参数按 `dt / transitionSeconds` 的最大步长线性逼近。降级过渡默认 `1.0 s`，恢复过渡默认 `2.0 s`。测试逐帧检查参数变化量，保证单帧没有数值跳变。

## 关键特效优先级与内存上限

每个特效配置包含角色、基础实例数、最大实例数、关键实例下限和单实例字节数。分配顺序包含以下约束：

1. 角色档位上限。
2. 全局实例上限。
3. 关键技能预留额度。非关键特效分配时会为尚未出现的关键技能保留实例和内存。
4. `memoryBudgetBytes` 总内存上限。
5. 单实例字节数换算出的数量上限。

`acquire` 成功后立即登记实例数和字节数；特效消亡时调用 `release`。内存峰值按累计最大值记录，任何时刻的已用内存都不会超过配置上限。负数数量、`INT64_MIN`、非法 profile、`NaN` 帧时间和非法 dt 都会被拒绝并计入统计，不会导致崩溃。

## LÖVE Lua 接入

```lua
local skillTexture = love.graphics.newImage("skill.png")
local skill = love.graphics.newParticleSystem(skillTexture, 512)
skill:setParticleLifetime(0.6, 1.0)
skill:setAdaptiveQualityEnabled(true, "key_skill")

-- 自动模式由实际帧时间驱动；也可以手动指定初始档位。
-- skill:setAdaptiveQualityTier("low")

local frameStart = love.timer.getTime()

-- 游戏原有更新与绘制流程
skill:update(dt)
love.graphics.draw(skill)

local frameTimeMs = (love.timer.getTime() - frameStart) * 1000
skill:recordAdaptiveFrameTime(frameTimeMs, dt)

local policy = skill:getAdaptiveQualityPolicy()
local stats = skill:getAdaptiveQualityStats()
```

可用角色字符串为 `key_skill`、`combat`、`ambient`、`cosmetic`。可用档位字符串为 `high`、`balanced`、`low`、`minimal`。

`getAdaptiveQualityPolicy()` 返回当前平滑值：

```lua
{
  tier = "low",
  mode = "automatic",
  countScale = 0.52,
  rateScale = 0.58,
  keyRetention = 0.78,
  visualScale = 1.10,
  alphaFloor = 0.92,
  contrastGain = 1.12,
  settled = true
}
```

`getAdaptiveQualityStats()` 返回帧数、非法输入、硬帧超时、分配与拒绝数量、关键特效数量、档位切换次数、当前实例数、实例峰值、当前内存、内存峰值和最近帧时间统计。

启用治理后，`ParticleSystem::draw` 会使用平滑的 `visualScale`、`alphaFloor` 和 `contrastGain` 调整顶点尺寸与颜色。这些值来自连续包络，不会在档位切换瞬间改变。未启用治理时，粒子系统保持原有发射和绘制路径。

## C++ 直接接入

```cpp
#include "AdaptiveEffectQualityGovernor.h"

using love::graphics::AdaptiveEffectQualityGovernor;

AdaptiveEffectQualityGovernor governor(AdaptiveEffectQualityGovernor::Config::lowEnd());

const uint32_t skillId = governor.registerProfile({
    AdaptiveEffectQualityGovernor::Role::KeySkill,
    "skill",
    240,
    240,
    0,
    256
});

governor.observeFrame(frameTimeMs, dtSeconds);

const auto decision = governor.acquire(skillId, dueParticleCount);
for (uint32_t i = 0; i < decision.acceptedCount; ++i)
    createSkillParticle();

governor.release(skillId, expiredParticleCount);
```

## 验证

运行独立测试、基准、CMake 构建和消毒器：

```bash
tests/adaptive_effect_quality/run_checks.sh
```

当前容器中的最终结果：

- 功能测试全部通过，覆盖预设档位、硬上限、关键优先级、可读性指标、平滑无跳变、迟滞恢复、异常输入、内存上限和轨道用量同步。
- 一小时战斗逻辑仿真运行 `216000` 帧，包含周期技能爆发、战斗、环境和装饰特效；结束后账本归零。
- 仿真稳态最大帧时间为 `12.7348 ms`，30 秒预热后超过 `16 ms` 的帧数为 `0`。
- 仿真中档位从 `high` 经 `balanced` 稳定到 `low`，下降切换 `2` 次、恢复切换 `0` 次。
- 关键技能请求覆盖率为 `99.77%`；`low` 和 `minimal` 下的综合可读性分数分别为 `0.86273` 和 `0.838225`。
- 一小时仿真内存峰值为 `86368` 字节，低于 `256 KiB` 测试上限。
- 治理器微基准中 `28800` 次帧调度的单次平均约为 `36–212 ns`，总耗时约 `1.0–6.1 ms`；`10000` 次分配与释放约 `0.18–0.30 ms`。波动来自同一台机器上的其他并行任务。
- `-Wall -Wextra -Wpedantic -Werror` 独立测试编译通过；ASan、UBSan 和 TSan 均未报告错误或竞争。
- `ParticleSystem.cpp` 与 `wrap_ParticleSystem.cpp` 已通过严格语法编译；当前环境缺少 SDL3 和系统 Lua 开发包，因此未完成完整 LÖVE CMake 构建和实际 Love 图形运行。

在具备完整依赖的环境中，可继续执行：

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

然后运行 `testing/tests/graphics.lua` 中新增的 `ParticleSystem` 自适应质量断言。
