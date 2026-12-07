-- ParticleSystem particle lighting contribution accumulation.
--
-- These tests exercise the Lua-facing API added to ParticleSystem:
--   setParticleLightingEnabled / isParticleLightingEnabled
--   setParticleLights / getParticleLights
--   setParticleLightingCullRect / clearParticleLightingCullRect / hasParticleLightingCullRect
--   updateParticleLighting / getParticleLightingTable
--   evaluateParticleLightingError
--
-- The exact normal/light math, the batch-light table contents and the
-- 10k-particle / 2 ms budget are covered by the standalone C++ harness in
-- testing/particle_lighting/ (run_check.sh), which compiles the same core
-- src/modules/graphics/ParticleLighting.cpp without SDL2.

if not love or not love.graphics or not love.image or not love.test or not love.test.graphics then
	return
end

local function makeTexture()
	local imageData = love.image.newImageData(4, 4)
	return love.graphics.newImage(imageData)
end

-- A particle system whose particles start at the origin with rotation 0,
-- so the integrated particle normal is +X for every emitted particle.
local function newLightingSystem(bufferSize)
	local system = love.graphics.newParticleSystem(makeTexture(), bufferSize or 256)
	system:setPosition(0, 0)
	system:setRotation(0, 0)
	return system
end

local function makeLight(x, y, overrides)
	local light = {
		x = x or 0,
		y = y or 0,
		z = 0,
		r = 1,
		g = 1,
		b = 1,
		intensity = 1,
		range = 0,
		attenuation = 1,
		attenuationPower = 2,
		enabled = true,
	}
	if overrides then
		for key, value in pairs(overrides) do
			light[key] = value
		end
	end
	return light
end

-- Boundary: particles exist but no light sources are configured.
love.test.graphics.particleLightingNoLights = function(test)
	local system = newLightingSystem(128)
	system:emit(64)
	test:assertEquals(64, system:getCount(), '64 particles emitted')

	system:setParticleLightingEnabled(true)
	test:assertTrue(system:isParticleLightingEnabled(), 'lighting enabled')
	system:setParticleLights({})

	local report = system:updateParticleLighting()
	test:assertNotNil(report, 'updateParticleLighting returns a report table')
	test:assertEquals('table', type(report), 'report is a table')
	test:assertEquals(0, #report.rows, 'table has no rows without lights')
	test:assertEquals(0, report.stats.lights, 'zero accepted lights')
	test:assertEquals(0, report.stats.rejectedLights, 'no rejected lights')
	test:assertFalse(report.stats.capExceeded, 'cap not exceeded')
	test:assertEquals(64, report.stats.particles, 'all particles sampled')
	test:assertTrue(report.stats.frame >= 1, 'frame counter advanced')

	local errorReport = system:evaluateParticleLightingError()
	test:assertTrue(errorReport.passed, 'error evaluation passes with no lights')

	local snapshot = system:getParticleLightingTable()
	test:assertEquals(0, #snapshot.rows, 'snapshot matches empty table')

	system:setParticleLightingEnabled(false)
	test:assertFalse(system:isParticleLightingEnabled(), 'lighting disabled')
end

-- Boundary: more light sources than the engine cap (MAX_PARTICLE_LIGHTS = 16).
love.test.graphics.particleLightingLightCap = function(test)
	local system = newLightingSystem(64)
	system:emit(16)
	system:setParticleLightingEnabled(true)

	local lights = {}
	for i = 1, 20 do
		lights[i] = makeLight(i * 10, i * 10)
	end
	system:setParticleLights(lights)

	local stored = system:getParticleLights()
	test:assertEquals(20, #stored, 'all supplied lights are stored')
	test:assertEquals(10, stored[1].x, 'first light position round-trips')
	test:assertEquals(200, stored[20].y, 'last light position round-trips')

	local report = system:updateParticleLighting()
	test:assertEquals(20, report.stats.inputLights, '20 lights supplied')
	test:assertEquals(16, report.stats.lights, 'cap accepts 16 lights')
	test:assertEquals(4, report.stats.rejectedLights, '4 lights rejected')
	test:assertTrue(report.stats.capExceeded, 'cap exceeded flag set')
	test:assertEquals(16, #report.rows, 'one table row per accepted light')

	local batchId = report.rows[1].batch
	for _, row in ipairs(report.rows) do
		test:assertEquals(batchId, row.batch, 'all rows belong to this batch')
		test:assertEquals(16, row.count, 'every row counts the 16 particles')
		test:assertTrue(row.light >= 0 and row.light < 16, 'light id stays under cap')
	end
end

-- Boundary: culled particles are counted separately and never contribute.
love.test.graphics.particleLightingCulled = function(test)
	local system = newLightingSystem(256)
	system:emit(100)
	system:setParticleLightingEnabled(true)
	system:setParticleLights({ makeLight(0, 0) })

	test:assertFalse(system:hasParticleLightingCullRect(), 'no cull rect by default')

	-- A rect far away from the origin particles excludes every particle.
	system:setParticleLightingCullRect(100000, 100000, 10, 10)
	test:assertTrue(system:hasParticleLightingCullRect(), 'cull rect active')

	local culledReport = system:updateParticleLighting()
	test:assertEquals(100, culledReport.stats.culled, 'all 100 particles culled')
	test:assertEquals(0, culledReport.stats.evaluated, 'no particle evaluated')
	test:assertEquals(1, #culledReport.rows, 'one row for the single light')
	test:assertEquals(100, culledReport.rows[1].culled, 'row records culled count')
	test:assertEquals(0, culledReport.rows[1].count, 'row visible count is zero')
	test:assertEquals(0, culledReport.rows[1].contribution, 'culled particles add no contribution')

	-- Clearing the rect brings the particles back into the accumulation.
	system:clearParticleLightingCullRect()
	test:assertFalse(system:hasParticleLightingCullRect(), 'cull rect cleared')

	local visibleReport = system:updateParticleLighting()
	test:assertEquals(0, visibleReport.stats.culled, 'no culled particles after clear')
	test:assertEquals(100, visibleReport.stats.evaluated, 'all 100 particles evaluated')
	test:assertTrue(visibleReport.rows[1].contribution > 0, 'visible particles contribute')
end

-- Boundary: attenuation evaluates to exactly zero.
love.test.graphics.particleLightingZeroAttenuation = function(test)
	local system = newLightingSystem(128)
	system:emit(32)
	system:setParticleLightingEnabled(true)
	system:setParticleLights({ makeLight(0, 0, { attenuation = 0 }) })

	local report = system:updateParticleLighting()
	test:assertEquals(32, report.stats.zeroAttenuationPairs, 'one zero-att pair per particle')
	test:assertEquals(1, #report.rows, 'one row')
	test:assertEquals(0, report.rows[1].contribution, 'luminance contribution is exactly zero')
	test:assertEquals(0, report.rows[1].r, 'red contribution is zero')
	test:assertEquals(0, report.rows[1].g, 'green contribution is zero')
	test:assertEquals(0, report.rows[1].b, 'blue contribution is zero')

	local errorReport = system:evaluateParticleLightingError()
	test:assertTrue(errorReport.passed, 'zero frame matches the double reference')
end

-- End-to-end normal/light contribution through the real ParticleSystem path,
-- plus the batch-merged table and the error evaluation.
love.test.graphics.particleLightingContributionAndError = function(test)
	local system = newLightingSystem(256)
	system:emit(100)

	-- Particles sit at the origin with normal +X; the white light is far on
	-- the +X axis with no distance cutoff, so N dot L is 1 for every particle.
	system:setParticleLights({ makeLight(1000, 0) })

	local report = system:updateParticleLighting()
	test:assertEquals(1, #report.rows, 'single batch-light row')
	local row = report.rows[1]
	test:assertEquals(100, row.count, '100 particles merged into the row')
	test:assertRange(row.contribution, 99.0, 101.0, 'merged luminance sums to ~100')
	test:assertRange(row.r, 99.0, 101.0, 'merged red channel sums to ~100')
	test:assertRange(row.g, 99.0, 101.0, 'merged green channel sums to ~100')
	test:assertRange(row.b, 99.0, 101.0, 'merged blue channel sums to ~100')
	test:assertRange(row.max, 0.9, 1.1, 'largest single-particle contribution ~= 1')

	local errorReport = system:evaluateParticleLightingError(1e-2)
	test:assertTrue(errorReport.passed, 'merged table matches double-precision reference')
	test:assertEquals(0, errorReport.countMismatches, 'particle counts match reference')
	test:assertEquals(1, errorReport.comparedRows, 'one row compared')
	print(('[particle_lighting] merged contribution=%.6f maxParticle=%.6f maxChannelError=%.3e')
		:format(row.contribution, row.max, errorReport.maxChannelError))
end

-- Performance gate: 10,000 particles with 4 lights must accumulate in <= 2 ms.
-- The C++ accumulator reports its own loop time in stats.micros; take the
-- best of three frames to avoid scheduler noise.
love.test.graphics.particleLightingTenThousandBudget = function(test)
	local system = newLightingSystem(10000)
	system:emit(10000)
	test:assertEquals(10000, system:getCount(), '10000 particles active')

	local lights = {}
	for i = 1, 4 do
		lights[i] = makeLight((i - 2) * 400, (i % 2 == 0) and 300 or -300, {
			range = 1200,
			attenuationPower = 2,
		})
	end
	system:setParticleLights(lights)

	local bestMicros = math.huge
	local report
	for _ = 1, 3 do
		report = system:updateParticleLighting()
		if report.stats.micros < bestMicros then
			bestMicros = report.stats.micros
		end
	end

	test:assertEquals(4, #report.rows, 'four batch-light rows')
	test:assertEquals(10000, report.stats.particles, '10000 particles accumulated')
	print(('[particle_lighting] 10000 particles x 4 lights best accumulate=%.1f us (budget 2000 us)')
		:format(bestMicros))
	test:assertTrue(bestMicros <= 2000,
		'10k particle lighting within 2 ms (best ' .. tostring(bestMicros) .. ' us)')
end
