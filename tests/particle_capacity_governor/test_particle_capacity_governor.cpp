#include "ParticleCapacityGovernor.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

using love::graphics::ParticleCapacityGovernor;
using Config = ParticleCapacityGovernor::Config;
using Profile = ParticleCapacityGovernor::Profile;
using Reason = ParticleCapacityGovernor::Reason;
using FrameRequest = ParticleCapacityGovernor::FrameRequest;

namespace
{

int g_failures = 0;
std::atomic<uint64_t> g_sink{0};

void reportFailure(const char *file, int line, const std::string &message)
{
	++g_failures;
	std::cerr << "FAIL " << file << ':' << line << " " << message << '\n';
}

#define EXPECT_TRUE(condition) \
	do { if (!(condition)) reportFailure(__FILE__, __LINE__, "EXPECT_TRUE(" #condition ")"); } while (0)

#define EXPECT_EQ(actual, expected) \
	do { \
		auto actualValue = (actual); \
		auto expectedValue = (expected); \
		if (!(actualValue == expectedValue)) \
			reportFailure(__FILE__, __LINE__, std::string("EXPECT_EQ(" #actual ", " #expected ") got ") + \
				std::to_string(static_cast<uint64_t>(actualValue)) + " expected " + \
				std::to_string(static_cast<uint64_t>(expectedValue))); \
	} while (0)

void checkInvariants(const ParticleCapacityGovernor &governor)
{
	const auto stats = governor.snapshot();
	EXPECT_TRUE(stats.used <= stats.hardCapacity);
	EXPECT_TRUE(stats.effectiveCapacity <= stats.hardCapacity);
	EXPECT_EQ(stats.used, governor.occupancy());
	EXPECT_EQ(stats.hardCapacity, governor.hardCapacity());
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
uint64_t particleWork(uint32_t index, uint64_t seed)
{
	uint64_t value = seed + static_cast<uint64_t>(index) * 0x9e3779b97f4a7c15ULL;
	for (int iteration = 0; iteration < 8; ++iteration)
	{
		value ^= value << 13;
		value ^= value >> 7;
		value ^= value << 17;
	}
	return value;
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
uint64_t benchmarkParticleWork(uint32_t index, uint64_t seed)
{
	const float x = static_cast<float>(seed & 0xffffffffu) + static_cast<float>(index);
	const float wave = sinf(x * 0.013f) * cosf(x * 0.027f) + sqrtf(std::fabs(x) + 1.0f);
	uint64_t value = seed ^ static_cast<uint64_t>(index) * 0x9e3779b97f4a7c15ULL;
	for (int iteration = 0; iteration < 4; ++iteration)
	{
		value ^= value << 13;
		value ^= value >> 7;
		value ^= value << 17;
	}
	return value ^ static_cast<uint64_t>(static_cast<int64_t>(wave * 1000000.0f));
}

int testPresetsAndHardCap()
{
	ParticleCapacityGovernor high(Config::high(1000));
	auto decision = high.admit(1000);
	EXPECT_EQ(decision.accepted, 1000u);
	EXPECT_EQ(decision.rejected, 0ULL);
	EXPECT_EQ(high.occupancy(), 1000u);
	checkInvariants(high);

	decision = high.admit(1);
	EXPECT_EQ(decision.accepted, 0u);
	EXPECT_EQ(decision.reason, Reason::Capacity);
	EXPECT_EQ(high.occupancy(), 1000u);

	ParticleCapacityGovernor low(Config::low(1000, 0.4f));
	decision = low.admit(1000);
	EXPECT_EQ(decision.accepted, 400u);
	EXPECT_EQ(decision.rejected, 600ULL);
	EXPECT_EQ(decision.reason, Reason::ProfileLimit);
	EXPECT_EQ(low.occupancy(), 400u);
	checkInvariants(low);

	low.release(100);
	EXPECT_EQ(low.occupancy(), 300u);
	decision = low.admit(100);
	EXPECT_EQ(decision.accepted, 100u);
	EXPECT_EQ(low.occupancy(), 400u);

	low.release(400);
	EXPECT_EQ(low.occupancy(), 0u);
	decision = low.admit(1000);
	EXPECT_EQ(decision.accepted, 400u);

	const auto stats = low.snapshot();
	EXPECT_EQ(stats.targetCapacity, 400u);
	EXPECT_TRUE(stats.profileRejectedParticles >= 1200ULL);
	return g_failures;
}

int testProfileTransitionIsDrainOnly()
{
	ParticleCapacityGovernor governor(Config::high(1000));
	EXPECT_EQ(governor.admit(1000).accepted, 1000u);

	governor.setProfile(Profile::Low, 0.4f);
	EXPECT_EQ(governor.occupancy(), 1000u);
	EXPECT_EQ(governor.targetCapacity(), 400u);

	auto decision = governor.admit(50);
	EXPECT_EQ(decision.accepted, 0u);
	EXPECT_EQ(decision.reason, Reason::ProfileLimit);
	EXPECT_EQ(governor.occupancy(), 1000u);

	for (uint32_t i = 0; i < 600; ++i)
		governor.release(1);
	EXPECT_EQ(governor.occupancy(), 400u);
	EXPECT_EQ(governor.admit(10).accepted, 0u);

	governor.release(1);
	EXPECT_EQ(governor.admit(10).accepted, 1u);
	governor.release(400);
	EXPECT_EQ(governor.occupancy(), 0u);

	governor.setProfile(Profile::High);
	EXPECT_EQ(governor.admit(1000).accepted, 400u);
	governor.tick(1.0);
	governor.release(400);
	EXPECT_EQ(governor.admit(1000).accepted, 1000u);
	checkInvariants(governor);

	ParticleCapacityGovernor ramp(Config::low(1000, 0.4f));
	EXPECT_EQ(ramp.admit(400).accepted, 400u);
	ramp.release(400);
	ramp.setProfile(Profile::High);
	ramp.tick(1.0 / 60.0);
	decision = ramp.admit(1000);
	EXPECT_TRUE(decision.accepted >= 450u && decision.accepted <= 461u);
	EXPECT_TRUE(decision.accepted < 1000u);

	return g_failures;
}

int testAdversarialInputs()
{
	ParticleCapacityGovernor governor(Config::high(64));

	auto decision = governor.admit(-1);
	EXPECT_EQ(decision.accepted, 0u);
	EXPECT_EQ(decision.reason, Reason::InvalidCount);

	decision = governor.admit(std::numeric_limits<std::int64_t>::min());
	EXPECT_EQ(decision.accepted, 0u);
	EXPECT_EQ(decision.reason, Reason::InvalidCount);

	decision = governor.admit(10, std::numeric_limits<float>::quiet_NaN(), 1.0f);
	EXPECT_EQ(decision.accepted, 0u);
	EXPECT_EQ(decision.reason, Reason::InvalidLifetime);

	decision = governor.admit(10, 1.0f, std::numeric_limits<float>::quiet_NaN());
	EXPECT_EQ(decision.accepted, 0u);
	EXPECT_EQ(decision.reason, Reason::InvalidLifetime);

	decision = governor.admit(10, -0.1f, 1.0f);
	EXPECT_EQ(decision.accepted, 0u);
	EXPECT_EQ(decision.reason, Reason::InvalidLifetime);

	decision = governor.admit(10, 1.0f, -2.0f);
	EXPECT_EQ(decision.accepted, 0u);
	EXPECT_EQ(decision.reason, Reason::InvalidLifetime);
	EXPECT_EQ(governor.occupancy(), 0u);

	for (int i = 0; i < 1000; ++i)
	{
		FrameRequest request{1.0 / 60.0, 1.0e30, {1.0f, 2.0f}};
		auto plan = governor.planFrame(request);
		EXPECT_TRUE(plan.accepted <= 64u);
		EXPECT_TRUE(std::isfinite(plan.carrySeconds));
	}
	EXPECT_TRUE(governor.occupancy() <= 64u);

	FrameRequest infiniteRate{1.0 / 60.0, std::numeric_limits<double>::infinity(), {1.0f, 1.0f}};
	auto plan = governor.planFrame(infiniteRate);
	EXPECT_TRUE(plan.accepted <= 64u);

	FrameRequest nanRate{1.0 / 60.0, std::numeric_limits<double>::quiet_NaN(), {1.0f, 1.0f}};
	plan = governor.planFrame(nanRate);
	EXPECT_EQ(plan.accepted, 0u);
	EXPECT_EQ(plan.reason, Reason::InvalidRate);

	FrameRequest nanDelta{std::numeric_limits<double>::quiet_NaN(), 100.0, {1.0f, 1.0f}};
	plan = governor.planFrame(nanDelta);
	EXPECT_EQ(plan.accepted, 0u);
	EXPECT_EQ(plan.reason, Reason::InvalidTimeStep);

	FrameRequest negativeDelta{-0.01, 100.0, {1.0f, 1.0f}};
	plan = governor.planFrame(negativeDelta);
	EXPECT_EQ(plan.reason, Reason::InvalidTimeStep);

	ParticleCapacityGovernor million(Config::high(1'000'000));
	decision = million.admit(1'000'000);
	EXPECT_EQ(decision.accepted, 1'000'000u);
	EXPECT_EQ(million.occupancy(), 1'000'000u);

	ParticleCapacityGovernor constrained(Config::high(1000));
	decision = constrained.admit(1'000'000);
	EXPECT_EQ(decision.accepted, 1000u);
	EXPECT_EQ(decision.rejected, 999'000ULL);
	EXPECT_EQ(constrained.occupancy(), 1000u);

	const auto stats = governor.snapshot();
	EXPECT_TRUE(stats.invalidRequests >= 2ULL);
	EXPECT_TRUE(stats.invalidLifetimeRequests >= 4ULL);
	EXPECT_TRUE(stats.rateClampedRequests >= 1001ULL);
	EXPECT_TRUE(stats.invalidRates >= 1ULL);
	EXPECT_TRUE(stats.invalidTimeSteps >= 2ULL);
	checkInvariants(governor);
	return g_failures;
}

int testConcurrentAdmission()
{
	constexpr int threadCount = 8;
	constexpr int iterationsPerThread = 20'000;
	ParticleCapacityGovernor governor(Config::high(100'000));
	std::atomic<uint64_t> acceptedTotal{0};
	std::vector<std::thread> threads;

	for (int threadIndex = 0; threadIndex < threadCount; ++threadIndex)
	{
		threads.emplace_back([&, threadIndex]() {
			uint64_t localChecksum = 0;
			for (int i = 0; i < iterationsPerThread; ++i)
			{
				const uint32_t requested = 1 + static_cast<uint32_t>((i + threadIndex) % 32);
				auto decision = governor.admit(static_cast<int64_t>(requested), 1.0f, 2.0f);
				if (decision.accepted != 0)
				{
					acceptedTotal.fetch_add(decision.accepted, std::memory_order_relaxed);
					localChecksum += particleWork(decision.accepted, static_cast<uint64_t>(i) + threadIndex);
					governor.release(decision.accepted);
				}
			}
			g_sink.fetch_add(localChecksum, std::memory_order_relaxed);
		});
	}

	for (auto &thread : threads)
		thread.join();

	EXPECT_EQ(governor.occupancy(), 0u);
	EXPECT_EQ(acceptedTotal.load(), governor.snapshot().acceptedParticles);

	std::atomic<bool> stop{false};
	std::vector<std::thread> frameThreads;
	for (int threadIndex = 0; threadIndex < 4; ++threadIndex)
	{
		frameThreads.emplace_back([&, threadIndex]() {
			for (int i = 0; i < 5000; ++i)
			{
				FrameRequest request{1.0 / 60.0, 1000.0 + threadIndex, {1.0f, 1.0f}};
				auto plan = governor.planFrame(request);
				if (plan.accepted != 0)
					governor.release(plan.accepted);
			}
			stop.store(true, std::memory_order_relaxed);
		});
	}

	for (auto &thread : frameThreads)
		thread.join();

	EXPECT_EQ(governor.occupancy(), 0u);
	checkInvariants(governor);
	return g_failures;
}

int testTenMinuteLogicalRun()
{
	constexpr uint32_t frames = 36'000;
	constexpr uint32_t lifetimeFrames = 60;
	ParticleCapacityGovernor governor(Config::low(4096, 0.5f));
	std::array<uint32_t, lifetimeFrames> history{};

	for (uint32_t frame = 0; frame < frames; ++frame)
	{
		const uint32_t slot = frame % lifetimeFrames;
		governor.release(history[slot]);

		FrameRequest request{1.0 / 60.0, 3000.0, {1.0f, 1.0f}};
		const auto plan = governor.planFrame(request);
		history[slot] = plan.accepted;

		if (frame % 3600 == 0)
			checkInvariants(governor);
	}

	uint64_t cohortTotal = 0;
	for (uint32_t count : history)
		cohortTotal += count;
	governor.release(static_cast<uint32_t>(cohortTotal));
	EXPECT_EQ(governor.occupancy(), 0u);

	const auto stats = governor.snapshot();
	EXPECT_EQ(stats.requests, frames);
	EXPECT_TRUE(stats.acceptedParticles > 1'000'000ULL);
	EXPECT_TRUE(stats.used <= stats.targetCapacity);
	checkInvariants(governor);
	return g_failures;
}

struct LegacyEmitter
{
	uint32_t capacity;
	uint32_t used = 0;
	float accumulator = 0.0f;
	uint64_t checksum = 0;

	explicit LegacyEmitter(uint32_t cap) : capacity(cap) {}

	uint32_t schedule(float deltaTime, float rate)
	{
		const float interval = 1.0f / rate;
		accumulator += deltaTime;
		uint32_t spawned = 0;
		while (accumulator > interval)
		{
			if (used < capacity)
			{
				++used;
				++spawned;
				checksum += benchmarkParticleWork(spawned, used);
			}
			accumulator -= interval;
		}
		return spawned;
	}

	void release(uint32_t count)
	{
		used = count >= used ? 0 : used - count;
	}
};

double elapsedSeconds(std::chrono::steady_clock::time_point start, std::chrono::steady_clock::time_point end)
{
	return std::chrono::duration_cast<std::chrono::duration<double>>(end - start).count();
}

void runBenchmark()
{
	constexpr int frames = 36'000;
	constexpr int repeats = 8;
	constexpr float deltaTime = 1.0f / 60.0f;
	constexpr float rate = 3000.0f;
	constexpr uint32_t capacity = 10'000'000;

	double legacyBest = std::numeric_limits<double>::infinity();
	double governorBest = std::numeric_limits<double>::infinity();
	uint64_t legacyChecksum = 0;
	uint64_t governorChecksum = 0;

	for (int repeat = 0; repeat < repeats; ++repeat)
	{
		LegacyEmitter legacy(capacity);
		auto start = std::chrono::steady_clock::now();
		for (int frame = 0; frame < frames; ++frame)
		{
			const uint32_t spawned = legacy.schedule(deltaTime, rate);
			g_sink += spawned;
		}
		auto end = std::chrono::steady_clock::now();
		legacyBest = std::min(legacyBest, elapsedSeconds(start, end));
		legacyChecksum += legacy.checksum;
	}

	for (int repeat = 0; repeat < repeats; ++repeat)
	{
		ParticleCapacityGovernor governor(Config::high(capacity));
		auto start = std::chrono::steady_clock::now();
		for (int frame = 0; frame < frames; ++frame)
		{
			FrameRequest request{static_cast<double>(deltaTime), static_cast<double>(rate), {1.0f, 1.0f}};
			const auto plan = governor.planFrame(request);
			for (uint32_t i = 0; i < plan.accepted; ++i)
				governorChecksum += benchmarkParticleWork(i, plan.accepted);
			g_sink += plan.accepted;
		}
		auto end = std::chrono::steady_clock::now();
		governorBest = std::min(governorBest, elapsedSeconds(start, end));
	}

	const double ratio = governorBest / legacyBest;
	std::printf("benchmark frames=%d repeats=%d legacy=%.4fms governor=%.4fms ratio=%.4f\n",
		frames, repeats, legacyBest * 1000.0, governorBest * 1000.0, ratio);
	std::printf("benchmark checksums legacy=%llu governor=%llu sink=%llu\n",
		static_cast<unsigned long long>(legacyChecksum),
		static_cast<unsigned long long>(governorChecksum),
		static_cast<unsigned long long>(g_sink.load()));

	if (ratio > 1.10)
	{
		std::cerr << "PERFORMANCE FAILURE: governor overhead ratio " << ratio << " exceeds 1.10\n";
		++g_failures;
	}
}

void readRssKb(long &currentRss, long &peakRss)
{
	currentRss = peakRss = -1;
	std::ifstream status("/proc/self/status");
	std::string line;
	while (std::getline(status, line))
	{
		if (line.rfind("VmRSS:", 0) == 0)
			currentRss = std::atol(line.c_str() + 6);
		else if (line.rfind("VmHWM:", 0) == 0)
			peakRss = std::atol(line.c_str() + 6);
	}
}

int runStress(int seconds)
{
	ParticleCapacityGovernor governor(Config::high(100'000));
	std::atomic<bool> stop{false};
	std::atomic<uint64_t> operations{0};
	std::vector<std::thread> workers;

	long rssBefore = -1, peakBefore = -1;
	readRssKb(rssBefore, peakBefore);

	for (int threadIndex = 0; threadIndex < 8; ++threadIndex)
	{
		workers.emplace_back([&, threadIndex]() {
			uint64_t local = 0;
			uint32_t randomState = 0x12345678u ^ static_cast<uint32_t>(threadIndex * 0x9e3779b9u);
			while (!stop.load(std::memory_order_relaxed))
			{
				randomState ^= randomState << 13;
				randomState ^= randomState >> 17;
				randomState ^= randomState << 5;
				const uint32_t requested = 1 + (randomState % 257);
				if ((randomState & 7u) == 0)
				{
					FrameRequest request{1.0 / 60.0, 1000.0 + (randomState % 5000), {1.0f, 2.0f}};
					const auto plan = governor.planFrame(request);
					local += plan.accepted;
					governor.release(plan.accepted);
				}
				else
				{
					const auto decision = governor.admit(static_cast<int64_t>(requested), 1.0f, 2.0f);
					local += decision.accepted;
					governor.release(decision.accepted);
				}
				operations.fetch_add(1, std::memory_order_relaxed);
			}
			g_sink.fetch_add(local, std::memory_order_relaxed);
		});
	}

	for (int remaining = seconds; remaining > 0; --remaining)
	{
		std::this_thread::sleep_for(std::chrono::seconds(1));
		long rss = -1, peak = -1;
		readRssKb(rss, peak);
		const auto stats = governor.snapshot();
		std::printf("stress second=%d rss=%ldKB peak=%ldKB used=%u accepted=%llu rejected=%llu ops=%llu\n",
			seconds - remaining + 1, rss, peak, stats.used,
			static_cast<unsigned long long>(stats.acceptedParticles),
			static_cast<unsigned long long>(stats.rejectedParticles),
			static_cast<unsigned long long>(operations.load()));
	}

	stop.store(true, std::memory_order_relaxed);
	for (auto &worker : workers)
		worker.join();

	long rssAfter = -1, peakAfter = -1;
	readRssKb(rssAfter, peakAfter);
	const auto stats = governor.snapshot();
	EXPECT_EQ(governor.occupancy(), 0u);
	std::printf("stress complete seconds=%d operations=%llu accepted=%llu rejected=%llu rssBefore=%ldKB rssAfter=%ldKB peakBefore=%ldKB peakAfter=%ldKB\n",
		seconds, static_cast<unsigned long long>(operations.load()),
		static_cast<unsigned long long>(stats.acceptedParticles),
		static_cast<unsigned long long>(stats.rejectedParticles),
		rssBefore, rssAfter, peakBefore, peakAfter);
	(void)peakBefore;
	(void)peakAfter;
	return g_failures;
}

int runAllChecks()
{
	testPresetsAndHardCap();
	testProfileTransitionIsDrainOnly();
	testAdversarialInputs();
	testConcurrentAdmission();
	testTenMinuteLogicalRun();

	if (g_failures == 0)
		std::cout << "all particle capacity governor checks passed\n";
	else
		std::cerr << g_failures << " particle capacity governor check(s) failed\n";
	return g_failures == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char **argv)
{
	bool runBenchmarkMode = false;
	int stressSeconds = 0;

	for (int i = 1; i < argc; ++i)
	{
		if (std::strcmp(argv[i], "--bench") == 0)
			runBenchmarkMode = true;
		else if (std::strcmp(argv[i], "--stress-seconds") == 0 && i + 1 < argc)
			stressSeconds = std::atoi(argv[++i]);
		else if (std::strcmp(argv[i], "--help") == 0)
		{
			std::cout << "usage: " << argv[0] << " [--bench] [--stress-seconds N]\n";
			return 0;
		}
	}

	int result = runAllChecks();
	if (runBenchmarkMode)
		runBenchmark();
	if (stressSeconds > 0)
		result |= runStress(stressSeconds);

	std::printf("sink=%llu\n", static_cast<unsigned long long>(g_sink.load()));
	return result == 0 && g_failures == 0 ? 0 : 1;
}
