# Particle lighting contribution verification

This directory verifies the particle lighting feature added to
`src/modules/graphics/ParticleLighting.*` and integrated into
`ParticleSystem`. The core is a dependency-free C++17 component, so the
checks compile directly with `g++` and do not need SDL2 or a full LÖVE build.

## The per-frame table

`ParticleLightingAccumulator` builds, every frame, the required table whose
rows are:

| batch | light source | particle count | lighting contribution |
| --- | --- | --- | --- |
| `batchId` (one `ParticleSystem`) | `lightId` (index in the accepted light list) | `particleCount` (non-culled particles) | `contributionR/G/B`, `contribution` (Rec. 709 luminance sum), `maxParticleContribution` |

Frame lifecycle: `beginFrame(lights, count)` clears the table and accepts at
most `MAX_PARTICLE_LIGHTS` (16) lights; `accumulateBatch(batchId, samples, n)`
walks the particles and merges each particle's normal/light result into the
batch-light row; `finishFrame()` finalizes stats and timing.

Lighting math per particle/light:

- normal is normalized (a zero/NaN normal falls back to `+Z`);
- light direction is normalized from particle to light (coincident positions
  use the particle normal);
- Lambert diffuse term is `max(0, dot(normal, lightDirection))`;
- distance curve is `clamp(1 - distance/range, 0, 1)^attenuationPower` when
  `range > 0` (exactly zero at/beyond the range), and `1` when `range == 0`;
- final factor is `light.attenuation * distanceCurve`; contribution is
  `light.color * light.intensity * diffuse * factor`.

## Boundary coverage

`test_particle_lighting.cpp` has one explicit case per required boundary:

- `testNoLights`: zero light sources -> zero rows, zero contribution, error
  evaluation passes;
- `testLightCountOverLimit`: 17 lights against the 16 cap and 20 lights
  against a configured cap of 4 -> only the cap is accepted, the rest are
  counted in `rejectedLightCount` with `lightCapExceeded = true`;
- `testCulledParticles`: culled samples are counted in `culledCount` and
  excluded from `particleCount` and every contribution sum;
- `testZeroAttenuation`: master `attenuation = 0` and distance at/beyond
  `range` produce exactly-zero, finite contributions and are counted in
  `zeroAttenuationPairs`;
- plus exact Lambert/merge checks, per-frame table rebuild, and the error
  evaluator (double-precision reference; tampered rows/counts are detected).

`testTenThousandBudget` lights 10,000 deterministic particles with 4 lights
and gates the median frame at `2000 us` (on the reference machine the median
is about 0.4-0.6 ms). The in-engine `stats.micros` value measured by the same
loop is what the Lua test asserts for `ParticleSystem` with 10,000 emitted
particles.

## Run

```bash
bash testing/particle_lighting/run_check.sh
```

The script builds an optimized binary, runs all checks and the performance
gate, builds an AddressSanitizer + UndefinedBehaviorSanitizer binary and runs
it with the perf gate skipped (instrumentation overhead), then configures and
runs the CMake/CTest target. Full output is written to
`testing/output/particle_lighting_report.txt`.

Or use CMake directly:

```bash
cmake -S testing/particle_lighting -B testing/particle_lighting/build-cmake -DCMAKE_BUILD_TYPE=Release
cmake --build testing/particle_lighting/build-cmake
ctest --test-dir testing/particle_lighting/build-cmake --output-on-failure
```

## Lua / LÖVE integration

`testing/tests/particle_lighting.lua` is part of the lovetest suite
(loaded by `testing/main.lua`) and exercises the real `ParticleSystem` Lua
API inside a built LÖVE binary:

```lua
local ps = love.graphics.newParticleSystem(texture, 10000)
ps:emit(10000)
ps:setParticleLights({ { x = 100, y = 0, r = 1, g = 0.9, b = 0.8, range = 500 } })
local report = ps:updateParticleLighting() -- also called automatically by ps:update(dt) when enabled
-- report.rows[i] = { batch, light, count, culled, r, g, b, contribution, max }
-- report.stats = { lights, rejectedLights, capExceeded, particles, evaluated,
--                  culled, zeroAttenuationPairs, micros, ... }
local errorReport = ps:evaluateParticleLightingError(1e-2)
```

`ps:setParticleLightingCullRect(x, y, w, h)` marks particles outside the
rectangle as culled for the table.
