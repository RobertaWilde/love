// Standalone verification for love::graphics::ParticleLightingAccumulator.
//
// Build with the provided CMake target or run_check.sh. It does not depend on
// SDL2 or the rest of LÖVE: it compiles the engine core directly and covers
// the required boundary cases plus the 10k-particle / 2 ms budget.

#include "ParticleLighting.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <tuple>
#include <vector>

using love::graphics::MAX_PARTICLE_LIGHTS;
using love::graphics::ParticleLightSample;
using love::graphics::ParticleLightSource;
using love::graphics::ParticleLightBatch;
using love::graphics::ParticleLightingAccumulator;
using love::graphics::ParticleLightingTable;
using love::graphics::ParticleLightingRow;
using love::graphics::ParticleLightingErrorReport;
using love::graphics::calculateParticleLightContribution;
using love::graphics::evaluateParticleLightingError;

namespace
{

int g_checks = 0;
int g_failures = 0;
bool g_skipPerfGate = false;

#define CHECK(cond)                                                                              \
	do {                                                                                         \
		++g_checks;                                                                              \
		if (!(cond))                                                                             \
		{                                                                                        \
			++g_failures;                                                                        \
			std::printf("  FAIL %s:%d: CHECK(%s)\n", __FILE__, __LINE__, #cond);               \
		}                                                                                        \
	} while (0)

#define CHECK_NEAR(actual, expected, epsilon)                                                    \
	do {                                                                                         \
		double checkActual_ = static_cast<double>(actual);                                       \
		double checkExpected_ = static_cast<double>(expected);                                   \
		++g_checks;                                                                              \
		if (std::isfinite(checkActual_) && std::fabs(checkActual_ - checkExpected_) <= (epsilon)) \
		{                                                                                        \
		}                                                                                        \
		else                                                                                     \
		{                                                                                        \
			++g_failures;                                                                        \
			std::printf("  FAIL %s:%d: CHECK_NEAR(%s = %.9g, %s = %.9g, eps=%g)\n",            \
				__FILE__, __LINE__, #actual, checkActual_, #expected, checkExpected_,           \
				static_cast<double>(epsilon));                                                   \
		}                                                                                        \
	} while (0)

uint32_t lcgState = 0x12345678u;

// Luminance coefficient of the tinted light produced by makeLight()
// (r=1, g=0.92, b=0.82, Rec. 709 weights).
constexpr double kTintedLightLuminance =
	0.2126 * 1.0 + 0.7152 * 0.92 + 0.0722 * 0.82;

float randomUnit(float scale)
{
	lcgState = lcgState * 1664525u + 1013904223u;
	return (static_cast<float>(lcgState >> 8) / static_cast<float>(1u << 24) - 0.5f) * 2.0f * scale;
}

ParticleLightSource makeLight(float x, float y, float range = 0.0f, float attenuation = 1.0f)
{
	ParticleLightSource light;
	light.x = x;
	light.y = y;
	light.z = 0.0f;
	light.r = 1.0f;
	light.g = 0.92f;
	light.b = 0.82f;
	light.intensity = 1.0f;
	light.range = range;
	light.attenuation = attenuation;
	light.attenuationPower = 1.0f;
	return light;
}

ParticleLightSample makeParticle(float x, float y, float nx, float ny, bool culled = false)
{
	ParticleLightSample sample;
	sample.x = x;
	sample.y = y;
	sample.z = 0.0f;
	sample.nx = nx;
	sample.ny = ny;
	sample.nz = 0.0f;
	sample.culled = culled;
	return sample;
}

void printTable(const ParticleLightingTable &table, uint64_t frameIndex)
{
	std::printf("\n[particle lighting table] frame=%llu rows=%zu\n",
		static_cast<unsigned long long>(frameIndex), table.rowCount());
	std::printf("  %-8s %-6s %-9s %-9s %-12s %-12s %-12s %-12s %-12s\n",
		"batch", "light", "count", "culled", "contribR", "contribG", "contribB",
		"luminance", "maxParticle");
	for (const auto &row : table.rows())
	{
		std::printf("  %-8u %-6u %-9u %-9u %-12.6f %-12.6f %-12.6f %-12.6f %-12.6f\n",
			row.batchId, row.lightId, row.particleCount, row.culledCount,
			row.contributionR, row.contributionG, row.contributionB,
			row.contribution, row.maxParticleContribution);
	}
}

// Boundary 1: particles exist but there are no light sources.
void testNoLights()
{
	std::printf("\n[case] no lights on particles\n");
	ParticleLightingAccumulator acc;

	std::vector<ParticleLightSample> particles;
	for (int i = 0; i < 256; ++i)
		particles.push_back(makeParticle(randomUnit(100), randomUnit(100), 0.0f, 1.0f));

	const ParticleLightingTable &table = acc.evaluate(1, particles.data(),
		static_cast<uint32_t>(particles.size()), nullptr, 0);

	CHECK(table.rowCount() == 0);
	CHECK(acc.stats().lightCount == 0);
	CHECK(acc.stats().inputLightCount == 0);
	CHECK(acc.stats().rejectedLightCount == 0);
	CHECK(acc.stats().lightCapExceeded == false);
	CHECK(table.totalContribution() == 0.0f);
	CHECK(acc.stats().particleEvaluated == particles.size());

	std::vector<ParticleLightBatch> batches = { { 1, particles } };
	ParticleLightingErrorReport error = acc.evaluateError(batches);
	CHECK(error.passed);
	CHECK(error.comparedRows == 0);
}

// Boundary 2: more lights than the engine cap.
void testLightCountOverLimit()
{
	std::printf("\n[case] light source count over cap\n");

	// Default engine cap is MAX_PARTICLE_LIGHTS (16).
	{
		ParticleLightingAccumulator acc;
		std::vector<ParticleLightSource> lights;
		for (uint32_t i = 0; i < MAX_PARTICLE_LIGHTS + 1; ++i)
			lights.push_back(makeLight(static_cast<float>(i) * 10.0f, 0.0f));

		std::vector<ParticleLightSample> particles = { makeParticle(0, 0, 0, 1) };
		acc.beginFrame(lights.data(), static_cast<uint32_t>(lights.size()));
		acc.accumulateBatch(7, particles.data(), 1);
		const ParticleLightingTable &table = acc.finishFrame();

		CHECK(acc.maxLights() == MAX_PARTICLE_LIGHTS);
		CHECK(acc.stats().lightCount == MAX_PARTICLE_LIGHTS);
		CHECK(acc.stats().inputLightCount == MAX_PARTICLE_LIGHTS + 1);
		CHECK(acc.stats().rejectedLightCount == 1);
		CHECK(acc.stats().lightCapExceeded);
		CHECK(table.rowCount() == MAX_PARTICLE_LIGHTS);
		for (const auto &row : table.rows())
			CHECK(row.lightId < MAX_PARTICLE_LIGHTS);
		CHECK(table.findRow(7, MAX_PARTICLE_LIGHTS) == nullptr);
	}

	// A tighter configured cap exercises the same overflow path.
	{
		ParticleLightingAccumulator acc;
		acc.setMaxLights(4);
		CHECK(acc.maxLights() == 4);

		std::vector<ParticleLightSource> lights;
		for (int i = 0; i < 20; ++i)
			lights.push_back(makeLight(static_cast<float>(i), static_cast<float>(i)));

		std::vector<ParticleLightSample> particles = { makeParticle(0, 0, 0, 1) };
		const ParticleLightingTable &table = acc.evaluate(3, particles.data(), 1,
			lights.data(), static_cast<uint32_t>(lights.size()));

		CHECK(acc.stats().lightCount == 4);
		CHECK(acc.stats().rejectedLightCount == 16);
		CHECK(acc.stats().lightCapExceeded);
		CHECK(table.rowCount() == 4);
		CHECK(table.findRow(3, 4) == nullptr);

		acc.setMaxLights(1000); // clamped to the hard engine cap
		CHECK(acc.maxLights() == MAX_PARTICLE_LIGHTS);
		acc.setMaxLights(0); // clamped to at least one
		CHECK(acc.maxLights() == 1);
	}
}

// Boundary 3: culled particles are excluded from counts and contribution.
void testCulledParticles()
{
	std::printf("\n[case] culled particles\n");
	ParticleLightingAccumulator acc;

	const uint32_t total = 100;
	const uint32_t culled = 40;
	std::vector<ParticleLightSample> particles;
	for (uint32_t i = 0; i < total; ++i)
	{
		// Every particle sits at the origin with a +Y normal; the single
		// light at (0,1) with no range gives each visible particle exactly 1.
		particles.push_back(makeParticle(0.0f, 0.0f, 0.0f, 1.0f, i < culled));
	}

	ParticleLightSource light = makeLight(0.0f, 1.0f);
	light.g = 1.0f;
	light.b = 1.0f; // white light: each visible particle contributes 1 luminance
	const ParticleLightingTable &table = acc.evaluate(11, particles.data(), total, &light, 1);

	CHECK(table.rowCount() == 1);
	const ParticleLightingRow *row = table.findRow(11, 0);
	CHECK(row != nullptr);
	if (row != nullptr)
	{
		CHECK(row->particleCount == total - culled);
		CHECK(row->culledCount == culled);
		CHECK_NEAR(row->contribution, static_cast<double>(total - culled), 1.0e-4);
		CHECK_NEAR(row->maxParticleContribution, 1.0, 1.0e-5);
	}
	CHECK(acc.stats().particleTotal == total);
	CHECK(acc.stats().particleEvaluated == total - culled);
	CHECK(acc.stats().particleCulled == culled);

	std::vector<ParticleLightBatch> batches = { { 11, particles } };
	ParticleLightingErrorReport error = acc.evaluateError(batches);
	CHECK(error.passed);
	CHECK(error.countMismatches == 0);
}

// Boundary 4: attenuation can evaluate to exactly zero.
void testZeroAttenuation()
{
	std::printf("\n[case] zero attenuation\n");

	// Master attenuation multiplier zero.
	{
		ParticleLightSource light = makeLight(0.0f, 5.0f, 10.0f, 0.0f);
		ParticleLightSample particle = makeParticle(0.0f, 0.0f, 0.0f, 1.0f);
		auto c = calculateParticleLightContribution<float>(particle, light);
		CHECK(c.attenuation == 0.0f);
		CHECK(c.r == 0.0f && c.g == 0.0f && c.b == 0.0f && c.luminance == 0.0f);
	}

	// Distance at the range cutoff: curve reaches exactly zero.
	{
		ParticleLightSource light = makeLight(0.0f, 10.0f, 10.0f, 1.0f);
		ParticleLightSample atCutoff = makeParticle(0.0f, 0.0f, 0.0f, 1.0f);
		auto c = calculateParticleLightContribution<float>(atCutoff, light);
		CHECK(c.attenuation == 0.0f);
		CHECK(c.luminance == 0.0f);

		ParticleLightSample beyond = makeParticle(0.0f, 0.0f, 0.0f, 1.0f);
		light.y = 100.0f;
		auto c2 = calculateParticleLightContribution<float>(beyond, light);
		CHECK(c2.attenuation == 0.0f);
		CHECK(std::isfinite(c2.luminance));
	}

	// End-to-end table: zero-attenuation pairs are counted and rows stay zero.
	{
		ParticleLightingAccumulator acc;
		std::vector<ParticleLightSource> lights = {
			makeLight(0.0f, 5.0f, 10.0f, 0.0f),   // master zero
			makeLight(0.0f, 100.0f, 10.0f, 1.0f)  // out of range
		};
		std::vector<ParticleLightSample> particles = {
			makeParticle(0.0f, 0.0f, 0.0f, 1.0f),
			makeParticle(1.0f, 1.0f, 0.0f, 1.0f)
		};
		const ParticleLightingTable &table = acc.evaluate(5, particles.data(), 2,
			lights.data(), static_cast<uint32_t>(lights.size()));

		CHECK(table.rowCount() == 2);
		CHECK(acc.stats().zeroAttenuationPairs == 4); // 2 particles x 2 zero lights
		for (const auto &row : table.rows())
		{
			CHECK(row.contribution == 0.0f);
			CHECK(std::isfinite(row.contributionR));
			CHECK(std::isfinite(row.contributionG));
			CHECK(std::isfinite(row.contributionB));
		}
	}
}

// Exact normal/light math and batch merge semantics.
void testLambertAndMerge()
{
	std::printf("\n[case] lambert normal math and batch merge\n");

	// Aligned normal with a linear range curve at half distance -> 0.25? Here
	// d = 5, range = 10, power = 1 -> curve = 0.5, N dot L = 1 -> 0.5.
	{
		ParticleLightSource light = makeLight(0.0f, 5.0f, 10.0f, 1.0f);
		ParticleLightSample aligned = makeParticle(0.0f, 0.0f, 0.0f, 1.0f);
		auto c = calculateParticleLightContribution<float>(aligned, light);
		CHECK_NEAR(c.ndotl, 1.0, 1.0e-6);
		CHECK_NEAR(c.attenuation, 0.5, 1.0e-6);
		CHECK_NEAR(c.luminance, 0.5 * (0.2126f * 1.0f + 0.7152f * 0.92f + 0.0722f * 0.82f), 1.0e-5);

		ParticleLightSample back = makeParticle(0.0f, 0.0f, 0.0f, -1.0f);
		auto cb = calculateParticleLightContribution<float>(back, light);
		CHECK(cb.ndotl == 0.0f);
		CHECK(cb.luminance == 0.0f);

		ParticleLightSample side = makeParticle(0.0f, 0.0f, 1.0f, 0.0f);
		auto cs = calculateParticleLightContribution<float>(side, light);
		CHECK(cs.ndotl == 0.0f);
		CHECK(cs.luminance == 0.0f);

		// Coincident light/particle with a facing normal is treated as aligned.
		ParticleLightSource coincident = makeLight(0.0f, 0.0f);
		auto cc = calculateParticleLightContribution<float>(aligned, coincident);
		CHECK_NEAR(cc.ndotl, 1.0, 1.0e-6);
		CHECK_NEAR(cc.luminance, kTintedLightLuminance, 1.0e-5);
	}

	// Merge is a SUM over particles, not an average: each particle contributes
	// 0.25 (d=3, range=4, power=1 -> curve 0.25), three identical particles.
	{
		ParticleLightingAccumulator acc;
		ParticleLightSource light = makeLight(0.0f, 3.0f, 4.0f, 1.0f);
		std::vector<ParticleLightSample> batchA(3, makeParticle(0.0f, 0.0f, 0.0f, 1.0f));
		std::vector<ParticleLightSample> batchB = { makeParticle(0.0f, 0.0f, 0.0f, 1.0f) };

		acc.beginFrame(&light, 1);
		acc.accumulateBatch(1, batchA.data(), static_cast<uint32_t>(batchA.size()));
		acc.accumulateBatch(2, batchB.data(), static_cast<uint32_t>(batchB.size()));
		const ParticleLightingTable &table = acc.finishFrame();

		const ParticleLightingRow *rowA = table.findRow(1, 0);
		const ParticleLightingRow *rowB = table.findRow(2, 0);
		CHECK(rowA != nullptr && rowB != nullptr);
		if (rowA && rowB)
		{
			CHECK(rowA->particleCount == 3);
			CHECK_NEAR(rowA->contributionR, 3.0 * 0.25, 1.0e-5);
			CHECK_NEAR(rowA->contribution, 3.0 * 0.25 * kTintedLightLuminance, 1.0e-4);
			CHECK_NEAR(rowA->maxParticleContribution, 0.25 * kTintedLightLuminance, 1.0e-6);
			CHECK(rowB->particleCount == 1);
			CHECK_NEAR(rowB->contributionR, 0.25, 1.0e-6);
			CHECK_NEAR(rowB->contribution, 0.25 * kTintedLightLuminance, 1.0e-6);
		}
		printTable(table, acc.stats().frameIndex);

		// The table is rebuilt every frame: frame 2 has one particle in batch A.
		acc.beginFrame(&light, 1);
		acc.accumulateBatch(1, batchB.data(), 1);
		const ParticleLightingTable &frame2 = acc.finishFrame();
		const ParticleLightingRow *frame2RowA = frame2.findRow(1, 0);
		CHECK(frame2.rowCount() == 1);
		CHECK(frame2RowA != nullptr);
		if (frame2RowA)
		{
			CHECK(frame2RowA->particleCount == 1);
			CHECK_NEAR(frame2RowA->contribution, 0.25 * kTintedLightLuminance, 1.0e-6);
		}
	}
}

// Error evaluation against an independent double-precision reference, plus
// detection of tampered/incorrect table rows.
void testErrorEvaluation()
{
	std::printf("\n[case] lighting error evaluation\n");
	ParticleLightingAccumulator acc;

	std::vector<ParticleLightSource> lights;
	for (int i = 0; i < 4; ++i)
		lights.push_back(makeLight(randomUnit(600), randomUnit(600), 800.0f, 1.0f));

	std::vector<ParticleLightBatch> batches;
	const uint32_t counts[3] = { 1200, 900, 600 };
	const uint32_t batchIds[3] = { 10, 20, 30 };
	for (int b = 0; b < 3; ++b)
	{
		ParticleLightBatch batch;
		batch.batchId = batchIds[b];
		for (uint32_t i = 0; i < counts[b]; ++i)
		{
			float nx = randomUnit(1.0f);
			float ny = randomUnit(1.0f);
			float len = std::sqrt(nx * nx + ny * ny) || 1.0f;
			batch.particles.push_back(makeParticle(randomUnit(500), randomUnit(500),
				nx / len, ny / len, (i % 37 == 0)));
		}
		batches.push_back(std::move(batch));
	}

	acc.beginFrame(lights.data(), static_cast<uint32_t>(lights.size()));
	for (const auto &batch : batches)
		acc.accumulateBatch(batch.batchId, batch.particles.data(),
			static_cast<uint32_t>(batch.particles.size()));
	const ParticleLightingTable &table = acc.finishFrame();

	ParticleLightingErrorReport report = acc.evaluateError(batches, 1.0e-2);
	std::printf("  reference rows=%llu compared=%llu maxAbs=%.9g maxChannel=%.9g rmse=%.9g "
		"meanAbs=%.9g maxRel=%.9g passed=%d\n",
		static_cast<unsigned long long>(report.comparedRows),
		static_cast<unsigned long long>(report.comparedRows),
		report.maxAbsError, report.maxChannelAbsError, report.rmse,
		report.meanAbsError, report.maxRelativeError, report.passed ? 1 : 0);

	CHECK(report.comparedRows == batches.size() * lights.size());
	CHECK(report.countMismatches == 0);
	CHECK(report.missingRows == 0);
	CHECK(report.passed);
	CHECK(report.maxChannelAbsError < 1.0e-2);

	// A corrupted contribution must be caught.
	ParticleLightingTable tampered = table;
	CHECK(tampered.rowCount() > 0);
	tampered.mutableRows()[0].contribution *= 3.0f;
	tampered.mutableRows()[0].contributionR *= 3.0f;
	ParticleLightingErrorReport badReport =
		evaluateParticleLightingError(tampered, batches, acc.activeLights(), 1.0e-2);
	CHECK(!badReport.passed);
	CHECK(badReport.maxChannelAbsError > 0.01);

	// A wrong particle count must be caught.
	ParticleLightingTable countTampered = table;
	countTampered.mutableRows()[0].particleCount += 7;
	ParticleLightingErrorReport countReport =
		evaluateParticleLightingError(countTampered, batches, acc.activeLights(), 1.0e-2);
	CHECK(!countReport.passed);
	CHECK(countReport.countMismatches >= 1);
}

// Performance gate: 10,000 particles lit by several sources must stay <= 2 ms.
void testTenThousandBudget()
{
	std::printf("\n[benchmark] 10000 particles lighting budget (2 ms)\n");
	constexpr uint32_t kParticleCount = 10000;
	constexpr double kBudgetMicros = 2000.0;

	std::vector<ParticleLightSample> particles;
	particles.reserve(kParticleCount);
	for (uint32_t i = 0; i < kParticleCount; ++i)
	{
		float nx = randomUnit(1.0f);
		float ny = randomUnit(1.0f);
		float len = std::sqrt(nx * nx + ny * ny) || 1.0f;
		particles.push_back(makeParticle(randomUnit(800.0f), randomUnit(600.0f), nx / len, ny / len));
	}

	std::vector<ParticleLightSource> fourLights;
	for (int i = 0; i < 4; ++i)
		fourLights.push_back(makeLight(randomUnit(900.0f), randomUnit(700.0f), 1200.0f));

	std::vector<ParticleLightSource> sixteenLights;
	for (uint32_t i = 0; i < MAX_PARTICLE_LIGHTS; ++i)
		sixteenLights.push_back(makeLight(randomUnit(900.0f), randomUnit(700.0f), 1200.0f));

	auto runFrames = [&](const std::vector<ParticleLightSource> &lights, int iterations) {
		ParticleLightingAccumulator acc;
		std::vector<double> micros;
		std::vector<double> internalMicros;
		micros.reserve(static_cast<size_t>(iterations));
		internalMicros.reserve(static_cast<size_t>(iterations));
		const ParticleLightingTable *last = nullptr;
		for (int frame = 0; frame < iterations; ++frame)
		{
			auto start = std::chrono::steady_clock::now();
			acc.beginFrame(lights.data(), static_cast<uint32_t>(lights.size()));
			acc.accumulateBatch(1, particles.data(), kParticleCount);
			last = &acc.finishFrame();
			auto end = std::chrono::steady_clock::now();
			micros.push_back(std::chrono::duration<double, std::micro>(end - start).count());
			internalMicros.push_back(acc.stats().accumulateMicros);
		}
		std::sort(micros.begin(), micros.end());
		std::sort(internalMicros.begin(), internalMicros.end());
		double median = micros[micros.size() / 2];
		size_t p95Index = (micros.size() - 1) * 95 / 100;
		double p95 = micros[p95Index];
		double internalMedian = internalMicros[internalMicros.size() / 2];
		double rowCount = last ? static_cast<double>(last->rowCount()) : 0.0;
		return std::tuple<double, double, double, double, double, double>(
			micros.front(), median, p95, micros.back(), internalMedian, rowCount);
	};

	// Warmup.
	runFrames(fourLights, 5);

	auto [min4, median4, p954, max4, internal4, rows4] = runFrames(fourLights, 41);
	std::printf("  4 lights  x 10000 particles: min=%.1f us median=%.1f us p95=%.1f us "
		"max=%.1f us (internal loop median=%.1f us, rows=%.0f)\n",
		min4, median4, p954, max4, internal4, rows4);

	auto [min16, median16, p9516, max16, internal16, rows16] = runFrames(sixteenLights, 21);
	std::printf("  16 lights x 10000 particles: min=%.1f us median=%.1f us p95=%.1f us "
		"max=%.1f us (internal loop median=%.1f us, rows=%.0f)\n",
		min16, median16, p9516, max16, internal16, rows16);

	CHECK(rows4 == 4.0);
	CHECK(rows16 == static_cast<double>(MAX_PARTICLE_LIGHTS));

	if (!g_skipPerfGate)
	{
		CHECK(median4 <= kBudgetMicros);
		if (median4 > kBudgetMicros)
			std::printf("  PERF FAIL: median %.1f us exceeds %.0f us budget\n", median4, kBudgetMicros);
		else
			std::printf("  PERF PASS: median %.1f us <= %.0f us (%.2fx headroom)\n",
				median4, kBudgetMicros, kBudgetMicros / median4);
	}
	else
	{
		std::printf("  PERF GATE SKIPPED (sanitizer build)\n");
	}
}

} // namespace

int main(int argc, char **argv)
{
	for (int i = 1; i < argc; ++i)
	{
		if (std::string(argv[i]) == "--skip-perf-gate")
			g_skipPerfGate = true;
	}

	std::printf("ParticleLighting standalone verification (C++17)\n");
	std::printf("MAX_PARTICLE_LIGHTS=%u\n", static_cast<unsigned>(MAX_PARTICLE_LIGHTS));

	testNoLights();
	testLightCountOverLimit();
	testCulledParticles();
	testZeroAttenuation();
	testLambertAndMerge();
	testErrorEvaluation();
	testTenThousandBudget();

	std::printf("\n==================================================\n");
	std::printf("checks=%d failures=%d -> %s\n", g_checks, g_failures,
		g_failures == 0 ? "ALL PASSED" : "HAS FAILURES");
	return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
