/**
 * Copyright (c) 2006-2026 LOVE Development Team
 *
 * This software is provided 'as-is', without any express or implied
 * warranty.  In no event will the authors be held liable for any damages
 * arising from the use of this software.
 *
 * Permission is granted to anyone to use this software for any purpose,
 * including commercial applications, and to alter it and redistribute it
 * freely, subject to the following restrictions:
 *
 * 1. The origin of this software must not be misrepresented; you must not
 *    claim that you wrote the original software. If you use this software
 *    in a product, an acknowledgment in the product documentation would be
 *    appreciated but is not required.
 * 2. Altered source versions must be plainly marked as such, and must not be
 *    misrepresented as being the original software.
 * 3. This notice may not be removed or altered from any source distribution.
 **/

#ifndef LOVE_GRAPHICS_PARTICLE_LIGHTING_H
#define LOVE_GRAPHICS_PARTICLE_LIGHTING_H

#include <cmath>
#include <cstdint>
#include <algorithm>
#include <vector>

namespace love
{
namespace graphics
{

// Hard cap on the number of light sources accumulated per frame. Lights
// beyond this limit are ignored for the contribution table and reported in
// ParticleLightingFrameStats::rejectedLightCount.
static constexpr uint32_t MAX_PARTICLE_LIGHTS = 16;

// A light source evaluated by the particle lighting pass.
// Coordinates share the world space of ParticleSystem positions.
struct ParticleLightSource
{
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;

	// Linear light color. Components may be greater than 1 for HDR values.
	float r = 1.0f;
	float g = 1.0f;
	float b = 1.0f;

	float intensity = 1.0f;

	// Cutoff distance. When positive the distance curve is exactly zero at
	// and beyond this distance. When zero there is no distance cutoff.
	float range = 0.0f;

	// Master attenuation multiplier. A value of zero makes the light
	// contribute nothing.
	float attenuation = 1.0f;

	// Exponent of the (1 - distance / range) distance curve.
	float attenuationPower = 2.0f;

	bool enabled = true;
};

// One particle sample consumed by the accumulator. The normal is normalized
// inside the lighting math. Culled samples are counted but never contribute.
struct ParticleLightSample
{
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;

	float nx = 0.0f;
	float ny = 0.0f;
	float nz = 1.0f;

	bool culled = false;
};

// One row of the per-frame table required by the feature:
//
//     batch (a ParticleSystem)  -  light source  -  particle count  -  contribution
//
// The contribution is the sum over the batch's non-culled particles of the
// Lambert term (normal . light direction) multiplied by light color,
// intensity and attenuation.
struct ParticleLightingRow
{
	uint32_t batchId = 0;
	uint32_t lightId = 0;

	// Number of non-culled particles evaluated for this batch/light pair.
	uint32_t particleCount = 0;

	// Number of culled particles observed in the batch.
	uint32_t culledCount = 0;

	// Merged lighting contribution summed over the batch, per channel.
	float contributionR = 0.0f;
	float contributionG = 0.0f;
	float contributionB = 0.0f;

	// Luminance-weighted scalar sum (Rec. 709).
	float contribution = 0.0f;

	// Largest single-particle scalar contribution stored in this row.
	float maxParticleContribution = 0.0f;
};

// The batch-light-particle-count-contribution table. It is cleared at the
// start of every frame and rebuilt by ParticleLightingAccumulator.
class ParticleLightingTable
{
public:
	void clear();

	// Finds the row for (batchId, lightId), creating a zeroed row if needed.
	// Returns the row index, which stays valid until the next clear().
	uint32_t ensureRow(uint32_t batchId, uint32_t lightId);

	const ParticleLightingRow *findRow(uint32_t batchId, uint32_t lightId) const;

	std::vector<ParticleLightingRow> &mutableRows() { return rows_; }
	const std::vector<ParticleLightingRow> &rows() const { return rows_; }
	size_t rowCount() const { return rows_.size(); }

	float totalContribution() const;
	uint64_t totalEvaluatedParticles() const;
	uint64_t totalCulledParticles() const;

private:
	std::vector<ParticleLightingRow> rows_;
};

// Counters and timing for the most recently accumulated frame.
struct ParticleLightingFrameStats
{
	uint64_t frameIndex = 0;

	uint32_t batchCount = 0;
	uint32_t lightCount = 0;
	uint32_t inputLightCount = 0;
	uint32_t rejectedLightCount = 0;
	bool lightCapExceeded = false;

	uint64_t particleTotal = 0;
	uint64_t particleEvaluated = 0;
	uint64_t particleCulled = 0;

	// Number of particle/light pairs whose final attenuation factor was
	// exactly zero (master attenuation zero or distance at/beyond range).
	uint64_t zeroAttenuationPairs = 0;

	uint32_t tableRowCount = 0;

	// Wall time spent inside the accumulation loops, in microseconds.
	double accumulateMicros = 0.0;
};

// A batch of particles belonging to one ParticleSystem.
struct ParticleLightBatch
{
	uint32_t batchId = 0;
	std::vector<ParticleLightSample> particles;
};

// Result of comparing the merged table against an independent per-particle
// reference evaluated in double precision.
struct ParticleLightingErrorReport
{
	uint64_t comparedRows = 0;
	uint64_t countMismatches = 0;
	uint64_t missingRows = 0;

	double maxAbsError = 0.0;
	double maxChannelAbsError = 0.0;
	double rmse = 0.0;
	double meanAbsError = 0.0;
	double maxRelativeError = 0.0;

	// Absolute per-channel error threshold used by passed.
	double tolerance = 1.0e-3;

	bool passed = false;
};

template <typename T>
struct ParticleLightContributionResult
{
	T r = T(0);
	T g = T(0);
	T b = T(0);
	T luminance = T(0);
	T ndotl = T(0);
	T attenuation = T(0);
};

// Pure lighting math for one particle/light pair: Lambert diffuse term from
// the particle normal and the light direction, multiplied by light color,
// intensity and a distance/master attenuation curve.
//
// The function is allocation-free and branch-light so 10k particles times
// several lights stay well inside the 2 ms budget. It never produces NaN or
// infinity for degenerate inputs (coincident positions, zero normals).
template <typename T>
ParticleLightContributionResult<T> calculateParticleLightContribution(
	const ParticleLightSample &particle, const ParticleLightSource &light)
{
	ParticleLightContributionResult<T> result;

	T nx = T(particle.nx);
	T ny = T(particle.ny);
	T nz = T(particle.nz);
	T normalLen2 = nx * nx + ny * ny + nz * nz;

	if (!std::isfinite(normalLen2) || normalLen2 < T(1e-12))
	{
		// Degenerate normal: fall back to a +Z facing normal.
		nx = T(0);
		ny = T(0);
		nz = T(1);
		normalLen2 = T(1);
	}

	T invNormalLength = T(1) / std::sqrt(normalLen2);
	nx *= invNormalLength;
	ny *= invNormalLength;
	nz *= invNormalLength;

	T dx = T(light.x) - T(particle.x);
	T dy = T(light.y) - T(particle.y);
	T dz = T(light.z) - T(particle.z);
	T distanceSquared = dx * dx + dy * dy + dz * dz;

	T lightX, lightY, lightZ;
	T distance;

	if (!std::isfinite(distanceSquared) || distanceSquared < T(1e-12))
	{
		// Light is exactly at the particle: let it arrive along the normal.
		lightX = nx;
		lightY = ny;
		lightZ = nz;
		distance = T(0);
	}
	else
	{
		distance = std::sqrt(distanceSquared);
		T invDistance = T(1) / distance;
		lightX = dx * invDistance;
		lightY = dy * invDistance;
		lightZ = dz * invDistance;
	}

	T ndotl = nx * lightX + ny * lightY + nz * lightZ;
	if (!std::isfinite(ndotl))
		ndotl = T(0);

	result.ndotl = ndotl > T(0) ? ndotl : T(0);

	T distanceCurve = T(1);
	if (light.range > 0.0f && std::isfinite(light.range))
	{
		T range = T(light.range);
		T t = T(1) - distance / range;
		t = std::max(T(0), std::min(T(1), t));

		T power = (light.attenuationPower > 0.0f && std::isfinite(light.attenuationPower))
			? T(light.attenuationPower) : T(2);

		// Fast paths for the common exponent values; std::pow is a library
		// call and shows up in the 10k-particle budget.
		if (power == T(1))
			distanceCurve = t;
		else if (power == T(2))
			distanceCurve = t * t;
		else
			distanceCurve = std::pow(t, power);
	}

	T masterAttenuation = (std::isfinite(light.attenuation) && light.attenuation > 0.0f)
		? T(light.attenuation) : T(0);

	T attenuation = masterAttenuation * distanceCurve;
	result.attenuation = attenuation;

	T diffuse = result.ndotl * attenuation;

	T intensity = (std::isfinite(light.intensity) && light.intensity > 0.0f)
		? T(light.intensity) : T(0);
	T red = std::isfinite(light.r) ? T(light.r) : T(0);
	T green = std::isfinite(light.g) ? T(light.g) : T(0);
	T blue = std::isfinite(light.b) ? T(light.b) : T(0);

	result.r = red * intensity * diffuse;
	result.g = green * intensity * diffuse;
	result.b = blue * intensity * diffuse;

	result.luminance = T(0.2126) * result.r + T(0.7152) * result.g + T(0.0722) * result.b;
	return result;
}

// Per-frame accumulator that builds the batch-light table.
//
// Usage per frame:
//     accumulator.beginFrame(lights, lightCount);
//     for each ParticleSystem batch:
//         accumulator.accumulateBatch(batchId, samples, sampleCount);
//     const auto &table = accumulator.finishFrame();
class ParticleLightingAccumulator
{
public:
	ParticleLightingAccumulator();

	// Lowers the accepted-light cap for testing; never above MAX_PARTICLE_LIGHTS.
	void setMaxLights(uint32_t maxLights);
	uint32_t maxLights() const { return maxLights_; }

	// Starts a new frame: clears the table and adopts the light list.
	// Only the first min(lightCount, maxLights()) lights are accepted.
	void beginFrame(const ParticleLightSource *lights, uint32_t lightCount);

	// Accumulates one batch of particles against the frame's accepted lights.
	void accumulateBatch(uint32_t batchId, const ParticleLightSample *particles, uint32_t count);

	// Finalizes the frame and returns the table (valid until the next beginFrame).
	const ParticleLightingTable &finishFrame();

	// Runs begin/accumulate/finish for a single batch and returns the table.
	const ParticleLightingTable &evaluate(uint32_t batchId,
		const ParticleLightSample *particles, uint32_t count,
		const ParticleLightSource *lights, uint32_t lightCount);

	const ParticleLightingTable &table() const { return table_; }
	const ParticleLightingFrameStats &stats() const { return stats_; }
	const std::vector<ParticleLightSource> &activeLights() const { return activeLights_; }

	// Compares the last frame's table against an independent double-precision
	// reference computed from the supplied batch inputs.
	ParticleLightingErrorReport evaluateError(const std::vector<ParticleLightBatch> &batches,
		double tolerance = 1.0e-3) const;

private:
	ParticleLightingTable table_;
	ParticleLightingFrameStats stats_;
	std::vector<ParticleLightSource> activeLights_;
	uint32_t maxLights_ = MAX_PARTICLE_LIGHTS;
	bool frameActive_ = false;
};

// Standalone error evaluation: recomputes every batch/light sum in double
// precision and compares it with the rows of the merged table.
ParticleLightingErrorReport evaluateParticleLightingError(
	const ParticleLightingTable &table,
	const std::vector<ParticleLightBatch> &batches,
	const std::vector<ParticleLightSource> &lights,
	double tolerance = 1.0e-3);

} // graphics
} // love

#endif // LOVE_GRAPHICS_PARTICLE_LIGHTING_H
