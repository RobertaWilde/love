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

#include "ParticleLighting.h"

#include <algorithm>
#include <chrono>
#include <cstdio>

namespace love
{
namespace graphics
{

namespace
{

using Clock = std::chrono::steady_clock;

double elapsedMicros(Clock::time_point start, Clock::time_point end)
{
	return std::chrono::duration<double, std::micro>(end - start).count();
}

// Copies a light into the accumulator's sanitized frame list so malformed
// values cannot poison the sums or produce NaN.
ParticleLightSource sanitizeLight(const ParticleLightSource &input)
{
	ParticleLightSource light = input;

	if (!std::isfinite(light.x)) light.x = 0.0f;
	if (!std::isfinite(light.y)) light.y = 0.0f;
	if (!std::isfinite(light.z)) light.z = 0.0f;

	if (!std::isfinite(light.r)) light.r = 0.0f;
	if (!std::isfinite(light.g)) light.g = 0.0f;
	if (!std::isfinite(light.b)) light.b = 0.0f;

	if (!std::isfinite(light.intensity) || light.intensity < 0.0f)
		light.intensity = 0.0f;

	if (!std::isfinite(light.range) || light.range < 0.0f)
		light.range = 0.0f;

	if (!std::isfinite(light.attenuation) || light.attenuation < 0.0f)
		light.attenuation = 0.0f;

	if (!std::isfinite(light.attenuationPower) || light.attenuationPower <= 0.0f)
		light.attenuationPower = 2.0f;
	else if (light.attenuationPower > 8.0f)
		light.attenuationPower = 8.0f;

	return light;
}

} // anonymous namespace

void ParticleLightingTable::clear()
{
	rows_.clear();
}

uint32_t ParticleLightingTable::ensureRow(uint32_t batchId, uint32_t lightId)
{
	for (uint32_t i = 0; i < rows_.size(); ++i)
	{
		if (rows_[i].batchId == batchId && rows_[i].lightId == lightId)
			return i;
	}

	ParticleLightingRow row;
	row.batchId = batchId;
	row.lightId = lightId;
	rows_.push_back(row);
	return static_cast<uint32_t>(rows_.size() - 1);
}

const ParticleLightingRow *ParticleLightingTable::findRow(uint32_t batchId, uint32_t lightId) const
{
	for (const ParticleLightingRow &row : rows_)
	{
		if (row.batchId == batchId && row.lightId == lightId)
			return &row;
	}
	return nullptr;
}

float ParticleLightingTable::totalContribution() const
{
	float total = 0.0f;
	for (const ParticleLightingRow &row : rows_)
		total += row.contribution;
	return total;
}

uint64_t ParticleLightingTable::totalEvaluatedParticles() const
{
	uint64_t total = 0;
	for (const ParticleLightingRow &row : rows_)
		total += row.particleCount;
	return total;
}

uint64_t ParticleLightingTable::totalCulledParticles() const
{
	uint64_t total = 0;
	for (const ParticleLightingRow &row : rows_)
		total += row.culledCount;
	return total;
}

ParticleLightingAccumulator::ParticleLightingAccumulator() = default;

void ParticleLightingAccumulator::setMaxLights(uint32_t maxLights)
{
	maxLights_ = std::max<uint32_t>(1, std::min<uint32_t>(maxLights, MAX_PARTICLE_LIGHTS));
}

void ParticleLightingAccumulator::beginFrame(const ParticleLightSource *lights, uint32_t lightCount)
{
	table_.clear();
	activeLights_.clear();
	frameActive_ = true;

	stats_ = ParticleLightingFrameStats();
	stats_.inputLightCount = lightCount;

	const uint32_t accepted = std::min(lightCount, maxLights_);
	stats_.lightCount = accepted;
	stats_.rejectedLightCount = lightCount - accepted;
	stats_.lightCapExceeded = lightCount > maxLights_;

	activeLights_.reserve(accepted);
	for (uint32_t i = 0; i < accepted; ++i)
		activeLights_.push_back(sanitizeLight(lights[i]));
}

void ParticleLightingAccumulator::accumulateBatch(uint32_t batchId,
	const ParticleLightSample *particles, uint32_t count)
{
	if (!frameActive_)
		beginFrame(nullptr, 0);

	const uint32_t lightCount = static_cast<uint32_t>(activeLights_.size());

	// Create every row for this batch up front so the hot loop can index the
	// vector without worrying about reallocation.
	uint32_t rowIndices[MAX_PARTICLE_LIGHTS];
	for (uint32_t lightIndex = 0; lightIndex < lightCount; ++lightIndex)
		rowIndices[lightIndex] = table_.ensureRow(batchId, lightIndex);

	++stats_.batchCount;
	stats_.particleTotal += count;

	const auto start = Clock::now();

	for (uint32_t particleIndex = 0; particleIndex < count; ++particleIndex)
	{
		const ParticleLightSample &particle = particles[particleIndex];

		if (particle.culled)
		{
			++stats_.particleCulled;
			for (uint32_t lightIndex = 0; lightIndex < lightCount; ++lightIndex)
				++table_.mutableRows()[rowIndices[lightIndex]].culledCount;
			continue;
		}

		++stats_.particleEvaluated;

		for (uint32_t lightIndex = 0; lightIndex < lightCount; ++lightIndex)
		{
			const ParticleLightSource &light = activeLights_[lightIndex];
			ParticleLightingRow &row = table_.mutableRows()[rowIndices[lightIndex]];

			if (!light.enabled)
				continue;

			const auto contribution = calculateParticleLightContribution<float>(particle, light);

			row.contributionR += contribution.r;
			row.contributionG += contribution.g;
			row.contributionB += contribution.b;
			row.contribution += contribution.luminance;
			row.maxParticleContribution = std::max(row.maxParticleContribution, contribution.luminance);

			if (contribution.attenuation == 0.0f)
				++stats_.zeroAttenuationPairs;
		}

		for (uint32_t lightIndex = 0; lightIndex < lightCount; ++lightIndex)
			++table_.mutableRows()[rowIndices[lightIndex]].particleCount;
	}

	const auto end = Clock::now();
	stats_.accumulateMicros += elapsedMicros(start, end);
}

const ParticleLightingTable &ParticleLightingAccumulator::finishFrame()
{
	stats_.tableRowCount = static_cast<uint32_t>(table_.rowCount());
	++stats_.frameIndex;
	frameActive_ = false;
	return table_;
}

const ParticleLightingTable &ParticleLightingAccumulator::evaluate(uint32_t batchId,
	const ParticleLightSample *particles, uint32_t count,
	const ParticleLightSource *lights, uint32_t lightCount)
{
	beginFrame(lights, lightCount);
	accumulateBatch(batchId, particles, count);
	return finishFrame();
}

ParticleLightingErrorReport ParticleLightingAccumulator::evaluateError(
	const std::vector<ParticleLightBatch> &batches, double tolerance) const
{
	return evaluateParticleLightingError(table_, batches, activeLights_, tolerance);
}

ParticleLightingErrorReport evaluateParticleLightingError(
	const ParticleLightingTable &table,
	const std::vector<ParticleLightBatch> &batches,
	const std::vector<ParticleLightSource> &lights,
	double tolerance)
{
	ParticleLightingErrorReport report;
	report.tolerance = tolerance;

	double squaredErrorSum = 0.0;
	double absoluteErrorSum = 0.0;
	size_t luminanceRowCount = 0;

	const size_t expectedRows = batches.size() * lights.size();
	if (table.rowCount() > expectedRows)
		report.missingRows += static_cast<uint64_t>(table.rowCount() - expectedRows);

	for (const ParticleLightBatch &batch : batches)
	{
		for (uint32_t lightIndex = 0; lightIndex < lights.size(); ++lightIndex)
		{
			double referenceR = 0.0;
			double referenceG = 0.0;
			double referenceB = 0.0;
			double referenceLuminance = 0.0;
			uint32_t visibleCount = 0;
			uint32_t culledCount = 0;

			for (const ParticleLightSample &particle : batch.particles)
			{
				if (particle.culled)
				{
					++culledCount;
					continue;
				}

				++visibleCount;
				const auto contribution = calculateParticleLightContribution<double>(particle, lights[lightIndex]);
				referenceR += contribution.r;
				referenceG += contribution.g;
				referenceB += contribution.b;
				referenceLuminance += contribution.luminance;
			}

			const ParticleLightingRow *row = table.findRow(batch.batchId, lightIndex);
			if (row == nullptr)
			{
				++report.missingRows;
				continue;
			}

			++report.comparedRows;

			if (row->particleCount != visibleCount || row->culledCount != culledCount)
				++report.countMismatches;

			const double errorR = std::fabs(static_cast<double>(row->contributionR) - referenceR);
			const double errorG = std::fabs(static_cast<double>(row->contributionG) - referenceG);
			const double errorB = std::fabs(static_cast<double>(row->contributionB) - referenceB);
			const double errorLuminance = std::fabs(static_cast<double>(row->contribution) - referenceLuminance);

			report.maxChannelAbsError = std::max(report.maxChannelAbsError,
				std::max(errorR, std::max(errorG, errorB)));
			report.maxAbsError = std::max(report.maxAbsError, errorLuminance);

			squaredErrorSum += errorLuminance * errorLuminance;
			absoluteErrorSum += errorLuminance;
			++luminanceRowCount;

			const double relativeDenominator = std::max(1.0, std::fabs(referenceLuminance));
			report.maxRelativeError = std::max(report.maxRelativeError,
				errorLuminance / relativeDenominator);
		}
	}

	report.rmse = luminanceRowCount > 0
		? std::sqrt(squaredErrorSum / static_cast<double>(luminanceRowCount)) : 0.0;
	report.meanAbsError = luminanceRowCount > 0
		? absoluteErrorSum / static_cast<double>(luminanceRowCount) : 0.0;

	report.passed = report.countMismatches == 0
		&& report.missingRows == 0
		&& report.maxChannelAbsError <= tolerance;

	return report;
}

} // graphics
} // love
