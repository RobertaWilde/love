# Particle Capacity Governor

`ParticleCapacityGovernor` is a header-only, C++17 scheduler for particle effect systems. It sits between an emitter's demand and a fixed-size particle pool. It does not allocate particle storage and does not grow with emission rate.

The integrated `love::graphics::ParticleSystem` owns one governor and routes both per-frame emission and immediate `emit` calls through it. The existing `Particle[size]` pool and vertex buffer remain the absolute memory bound.

## Continuity rules

- `hardCapacity` is the absolute pool limit. Admission never reserves more slots than this limit.
- `profileCapacity` / the active quality profile is the desired visible population for a device tier.
- Lowering the profile target never removes live particles. The governor stops admitting new particles above the target and lets existing particles expire naturally.
- Raising the target moves a fixed-point smoothing envelope toward the new ceiling at `smoothingRate` per second. This avoids a sudden large batch and frame hitches.
- Every admission is an atomic compare-and-swap on occupancy, so concurrent requestors cannot over-commit the pool.

## C++ usage

```cpp
#include "modules/graphics/ParticleCapacityGovernor.h"

using love::graphics::ParticleCapacityGovernor;

ParticleCapacityGovernor governor(
    ParticleCapacityGovernor::Config::low(poolSize, 0.5f));

ParticleCapacityGovernor::FrameRequest request;
request.deltaTime = dt;
request.emissionRate = rate;
request.lifetime.min = minLifetime;
request.lifetime.max = maxLifetime;

ParticleCapacityGovernor::FramePlan plan = governor.planFrame(request);
for (uint32_t i = 0; i < plan.accepted; ++i)
    spawnParticle(i, plan.accepted);
```

For an immediate burst:

```cpp
auto decision = governor.admit(requestedCount, minLifetime, maxLifetime);
for (uint32_t i = 0; i < decision.accepted; ++i)
    spawnParticle();
```

The effect system can synchronize exact pool occupancy after its own particle update with `setOccupancy(count)`, or report individual deaths with `release(count)`. `ParticleSystem` uses `setOccupancy(activeParticles)` immediately before scheduling each frame/burst.

## Lua usage

```lua
psystem:setCapacityProfile('low', 0.5)   -- 'high', 'balanced', 'low'; optional scale for 'low'/'custom'
psystem:getCapacityProfile()              -- 'low'
local stats = psystem:getCapacityStats()
psystem:resetCapacityStats()
```

For `'custom'`, the optional second argument is the target fraction of the buffer size (for example `0.25`).

`getCapacityStats()` returns cumulative counters including `acceptedParticles`, `rejectedParticles`, `capacityRejectedParticles`, `profileRejectedParticles`, `invalidCount`-related `invalidRequests`, `invalidLifetimeRequests`, `invalidRates`, `rateClampedRequests`, and `lastReason`.

## Input handling

- Negative signed counts return `InvalidCount` with zero accepted.
- NaN/infinite or negative particle lifetime ranges return `InvalidLifetime`.
- NaN/negative frame time returns `InvalidTimeStep`.
- NaN/negative emission rate returns `InvalidRate`.
- Finite but extreme rates and positive infinity are normalized to `1,000,000` particles/second and counted in `rateClampedRequests`; the hard pool still bounds actual spawns.
- Frame delta is capped at one second for emission accounting to prevent accumulator spirals; the particle simulation itself still receives the engine delta.

All rejection reasons are available as stable strings through `ParticleCapacityGovernor::toString`.

## Verification

Run the standalone checks:

```sh
tests/particle_capacity_governor/run_checks.sh
```

Or configure the standalone CMake target:

```sh
cmake -S tests/particle_capacity_governor -B /tmp/particle-capacity-governor
cmake --build /tmp/particle-capacity-governor
/tmp/particle-capacity-governor/particle_capacity_governor_test --bench
```

The test covers high/low presets, drain-only profile transitions, negative and `INT64_MIN` counts, NaN lifetimes, `1e30`/infinite/NaN rates, million-request bursts, eight-thread admission races, concurrent frame planning, AddressSanitizer/UBSan, ThreadSanitizer, a compressed 36,000-frame ten-minute simulation, and a same-workload benchmark against the legacy accumulator/cap path.

A real multithreaded soak can be started with:

```sh
tests/particle_capacity_governor/run_checks.sh
STRESS_SECONDS=600 tests/particle_capacity_governor/run_checks.sh
```

Observed in the delivery environment with g++ 15.2.0 and C++17:

- `tests/particle_capacity_governor/run_checks.sh` completes successfully with `-Wall -Wextra -Wpedantic -Werror`.
- The AddressSanitizer/UBSan and ThreadSanitizer builds pass the functional, adversarial-input, concurrent-admission, and compressed ten-minute simulations.
- The same-workload benchmark reports a governor/legacy best-time ratio around `0.67` for the full scheduling plus representative particle-work path; the O(1) pure scheduling path is around `0.78` of the legacy accumulator loop.
- A direct `--stress-seconds 600` run with eight worker threads completed 600 seconds and about `3.96` billion mixed admission/frame requests. Final occupancy was `0`; process RSS stayed in the approximately `4.7–4.9 MB` range instead of growing with request count.

The full LÖVE CMake build was not executed in this minimal container because the platform development packages (for example SDL2 and a Lua implementation) are not installed. `ParticleSystem.cpp` and `wrap_ParticleSystem.cpp` were checked with `g++ -fsyntax-only` against the repository headers; the Lua wrapper check used a minimal Lua API declaration stub because no system Lua headers are present.
