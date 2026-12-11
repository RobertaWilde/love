#include "AdaptiveEffectQualityGovernor.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

using love::graphics::AdaptiveEffectQualityGovernor;
using Config = AdaptiveEffectQualityGovernor::Config;
using Role = AdaptiveEffectQualityGovernor::Role;
using Tier = AdaptiveEffectQualityGovernor::Tier;
using Reason = AdaptiveEffectQualityGovernor::Reason;
using Profile = AdaptiveEffectQualityGovernor::Profile;
using Decision = AdaptiveEffectQualityGovernor::Decision;
using Stats = AdaptiveEffectQualityGovernor::Stats;
using Transition = AdaptiveEffectQualityGovernor::Transition;

namespace
{

int g_failures = 0;
int g_soakSeconds = 3600;

void reportFailure(const char *file, int line, const std::string &message)
{
    ++g_failures;
    std::cerr << "FAIL " << file << ':' << line << " " << message << '\n';
}

#define EXPECT_TRUE(condition) \
    do { if (!(condition)) reportFailure(__FILE__, __LINE__, "EXPECT_TRUE(" #condition ")"); } while (0)

#define EXPECT_FALSE(condition) \
    do { if ((condition)) reportFailure(__FILE__, __LINE__, "EXPECT_FALSE(" #condition ")"); } while (0)

#define EXPECT_EQ(actual, expected) \
    do { \
        auto actualValue = (actual); \
        auto expectedValue = (expected); \
        if (!(actualValue == expectedValue)) \
            reportFailure(__FILE__, __LINE__, std::string("EXPECT_EQ(" #actual ", " #expected ") got ") + \
                std::to_string(static_cast<std::uint64_t>(actualValue)) + " expected " + \
                std::to_string(static_cast<std::uint64_t>(expectedValue))); \
    } while (0)

#define EXPECT_NEAR(actual, expected, epsilon) \
    do { \
        double actualValue = static_cast<double>(actual); \
        double expectedValue = static_cast<double>(expected); \
        if (std::abs(actualValue - expectedValue) > static_cast<double>(epsilon)) \
            reportFailure(__FILE__, __LINE__, std::string("EXPECT_NEAR(" #actual ", " #expected ") got ") + \
                std::to_string(actualValue) + " expected " + std::to_string(expectedValue)); \
    } while (0)

void settleEnvelope(AdaptiveEffectQualityGovernor &governor, double seconds)
{
    const double step = 1.0 / 60.0;
    const int frames = static_cast<int>(std::ceil(seconds / step));
    for (int i = 0; i < frames; ++i)
        governor.tick(step);
}

void feedFrames(AdaptiveEffectQualityGovernor &governor, double frameTimeMs, int frames)
{
    const double dt = 1.0 / 60.0;
    for (int i = 0; i < frames; ++i)
        governor.observeFrame(frameTimeMs, dt);
}

float readabilityScore(const AdaptiveEffectQualityGovernor::Policy &policy,
                       std::uint32_t accepted, std::uint32_t requested)
{
    const double coverage = requested == 0 ? 1.0 : static_cast<double>(accepted) / requested;
    const double visualMass = static_cast<double>(policy.visualScale) *
        static_cast<double>(policy.visualScale) *
        static_cast<double>(policy.alphaFloor);
    return static_cast<float>(coverage * visualMass);
}

void testPresetsAndHardLimits()
{
    Config config = Config::lowEnd(4096);
    config.maxTotalInstances = 64;
    config.memoryBudgetBytes = 4096;

    AdaptiveEffectQualityGovernor governor(config);
    const std::uint32_t keyId = governor.registerProfile(
        Profile{Role::KeySkill, "key_skill", 32, 32, 0, 64});
    const std::uint32_t cosmeticId = governor.registerProfile(
        Profile{Role::Cosmetic, "cosmetic", 32, 32, 0, 32});

    Decision keyDecision = governor.acquire(keyId, 100);
    EXPECT_EQ(keyDecision.acceptedCount, 32u);
    EXPECT_EQ(keyDecision.rejectedCount, 68ull);
    EXPECT_EQ(keyDecision.reason, Reason::RoleLimit);
    EXPECT_EQ(governor.activeInstanceCount(), 32u);

    Decision cosmeticDecision = governor.acquire(cosmeticId, 100);
    EXPECT_EQ(cosmeticDecision.acceptedCount, 32u);
    EXPECT_EQ(governor.activeInstanceCount(), 64u);
    EXPECT_TRUE(governor.memoryUsedBytes() <= config.memoryBudgetBytes);

    governor.release(keyId, 32);
    governor.release(cosmeticId, 32);
    EXPECT_EQ(governor.activeInstanceCount(), 0u);
    EXPECT_EQ(governor.memoryUsedBytes(), 0ull);

    governor.setManualTier(Tier::Low);
    settleEnvelope(governor, 3.0);
    EXPECT_TRUE(governor.policy().settled);
    EXPECT_NEAR(governor.policy().countScale, 0.52f, 1.0e-4f);
    EXPECT_EQ(governor.roleUsage(Role::KeySkill).cap, 24u);
    EXPECT_EQ(governor.roleUsage(Role::Cosmetic).cap, 16u);

    keyDecision = governor.acquire(keyId, 100);
    EXPECT_EQ(keyDecision.acceptedCount, 24u);
    cosmeticDecision = governor.acquire(cosmeticId, 100);
    EXPECT_EQ(cosmeticDecision.acceptedCount, 16u);
    EXPECT_EQ(governor.activeInstanceCount(), 40u);
    EXPECT_TRUE(governor.memoryPeakBytes() <= config.memoryBudgetBytes);

    governor.release(keyId, 24);
    governor.release(cosmeticId, 16);
}

void testKeyPriorityAndReadability()
{
    Config config = Config::lowEnd(1ull * 1024ull * 1024ull);
    config.maxTotalInstances = 200;

    AdaptiveEffectQualityGovernor governor(config);
    const std::uint32_t keyId = governor.registerProfile(
        Profile{Role::KeySkill, "skill", 120, 120, 0, 128});
    const std::uint32_t combatId = governor.registerProfile(
        Profile{Role::Combat, "combat", 160, 160, 0, 96});
    const std::uint32_t ambientId = governor.registerProfile(
        Profile{Role::Ambient, "ambient", 100, 100, 0, 64});
    const std::uint32_t cosmeticId = governor.registerProfile(
        Profile{Role::Cosmetic, "cosmetic", 100, 100, 0, 48});

    governor.setManualTier(Tier::Low);
    settleEnvelope(governor, 3.0);
    const AdaptiveEffectQualityGovernor::Policy lowPolicy = governor.policy();
    EXPECT_NEAR(lowPolicy.keyRetention, 0.78f, 1.0e-4f);
    EXPECT_TRUE(lowPolicy.visualScale >= 1.08f);
    EXPECT_TRUE(lowPolicy.alphaFloor >= 0.90f);

    const Decision cosmetic = governor.acquire(cosmeticId, 1000);
    const Decision ambient = governor.acquire(ambientId, 1000);
    const Decision combat = governor.acquire(combatId, 1000);
    EXPECT_EQ(cosmetic.acceptedCount, 52u);
    EXPECT_EQ(ambient.acceptedCount, 52u);
    EXPECT_EQ(combat.acceptedCount, 3u);

    const Decision key = governor.acquire(keyId, 120);
    EXPECT_EQ(key.acceptedCount, 93u);
    EXPECT_TRUE(key.keyProtected);
    EXPECT_EQ(governor.activeInstanceCount(), 200u);

    const float lowScore = readabilityScore(lowPolicy, key.acceptedCount, 120);
    std::cout << "low key readability score=" << lowScore << '\n';
    EXPECT_TRUE(lowScore >= 0.75f);

    governor.resetLedger();
    governor.setManualTier(Tier::Minimal);
    settleEnvelope(governor, 4.0);
    const AdaptiveEffectQualityGovernor::Policy minimalPolicy = governor.policy();
    const Decision minimalKey = governor.acquire(keyId, 120);
    EXPECT_EQ(minimalKey.acceptedCount, 84u);
    const float minimalScore = readabilityScore(minimalPolicy, minimalKey.acceptedCount, 120);
    std::cout << "minimal key readability score=" << minimalScore << '\n';
    EXPECT_TRUE(minimalScore >= 0.75f);
    EXPECT_TRUE(governor.memoryPeakBytes() <= config.memoryBudgetBytes);

    governor.release(keyId, minimalKey.acceptedCount);
}

void testSmoothTransitionsDoNotJump()
{
    Config config;
    config.downTransitionSeconds = 1.0;
    config.recoverTransitionSeconds = 2.0;
    config.tierCooldownSeconds = 0.0;

    AdaptiveEffectQualityGovernor governor(config);
    const std::uint32_t effectId = governor.registerProfile(
        Profile{Role::KeySkill, "skill", 100, 100, 0, 64});
    EXPECT_EQ(governor.acquire(effectId, 50).acceptedCount, 50u);

    float previousCountScale = governor.policy().countScale;
    float previousVisualScale = governor.policy().visualScale;
    governor.setManualTier(Tier::Low);

    const double dt = 1.0 / 60.0;
    for (int frame = 0; frame < 180; ++frame)
    {
        governor.tick(dt);
        const auto policy = governor.policy();
        const float maximumCountStep = static_cast<float>(dt / config.downTransitionSeconds) + 1.0e-5f;
        const float maximumVisualStep = maximumCountStep;
        EXPECT_TRUE(std::abs(policy.countScale - previousCountScale) <= maximumCountStep);
        EXPECT_TRUE(std::abs(policy.visualScale - previousVisualScale) <= maximumVisualStep);
        previousCountScale = policy.countScale;
        previousVisualScale = policy.visualScale;
        EXPECT_EQ(governor.activeInstanceCount(), 50u);
    }

    EXPECT_TRUE(governor.policy().settled);
    EXPECT_NEAR(governor.policy().countScale, 0.52f, 1.0e-4f);
    EXPECT_EQ(governor.activeInstanceCount(), 50u);

    previousCountScale = governor.policy().countScale;
    governor.setManualTier(Tier::High);
    for (int frame = 0; frame < 240; ++frame)
    {
        governor.tick(dt);
        const auto policy = governor.policy();
        const float maximumStep = static_cast<float>(dt / config.recoverTransitionSeconds) + 1.0e-5f;
        EXPECT_TRUE(std::abs(policy.countScale - previousCountScale) <= maximumStep);
        previousCountScale = policy.countScale;
    }

    EXPECT_TRUE(governor.policy().settled);
    EXPECT_NEAR(governor.policy().countScale, 1.0f, 1.0e-4f);
    EXPECT_EQ(governor.activeInstanceCount(), 50u);
    governor.release(effectId, 50);
}

void testHysteresisAndRecovery()
{
    Config config;
    config.hardFrameMs = 16.0;
    config.downP95Ms = 15.0;
    config.recoverP95Ms = 11.0;
    config.downConfirmSeconds = 0.2;
    config.recoverDwellSeconds = 0.5;
    config.tierCooldownSeconds = 0.2;
    config.evaluateIntervalSeconds = 0.1;
    config.statsWindowSeconds = 0.75;

    AdaptiveEffectQualityGovernor governor(config);
    feedFrames(governor, 18.0, 180);
    EXPECT_TRUE(governor.snapshot().downshifts >= 2u);
    EXPECT_EQ(governor.tier(), Tier::Minimal);

    const std::uint32_t downshiftsBeforeHold = governor.snapshot().downshifts;
    const std::uint32_t upshiftsBeforeHold = governor.snapshot().upshifts;
    feedFrames(governor, 13.0, 120);
    EXPECT_EQ(governor.tier(), Tier::Minimal);
    EXPECT_EQ(governor.snapshot().downshifts, downshiftsBeforeHold);
    EXPECT_EQ(governor.snapshot().upshifts, upshiftsBeforeHold);

    feedFrames(governor, 10.0, 420);
    EXPECT_EQ(governor.tier(), Tier::High);
    EXPECT_TRUE(governor.snapshot().upshifts >= 3u);

    for (const Transition &transition : governor.transitions())
    {
        const int from = static_cast<int>(transition.from);
        const int to = static_cast<int>(transition.to);
        EXPECT_TRUE(std::abs(to - from) == 1);
    }
}

void testAdversarialInputsAndMemoryCap()
{
    Config config;
    config.maxTotalInstances = 64;
    config.memoryBudgetBytes = 4096;
    AdaptiveEffectQualityGovernor governor(config);
    const std::uint32_t profileId = governor.registerProfile(
        Profile{Role::Combat, "combat", 64, 64, 0, 64});

    governor.recordFrameTime(std::numeric_limits<double>::quiet_NaN());
    governor.recordFrameTime(-1.0);
    governor.recordFrameTime(std::numeric_limits<double>::infinity());
    governor.tick(std::numeric_limits<double>::quiet_NaN());
    governor.tick(-1.0);
    const Stats invalidStats = governor.snapshot();
    EXPECT_TRUE(invalidStats.invalidFrameTimes >= 3ull);
    EXPECT_TRUE(invalidStats.invalidDeltaTimes >= 1ull);

    Decision invalidProfile = governor.acquire(999, 10);
    EXPECT_EQ(invalidProfile.acceptedCount, 0u);
    EXPECT_EQ(invalidProfile.reason, Reason::InvalidProfile);

    Decision negative = governor.acquire(profileId, -1);
    EXPECT_EQ(negative.acceptedCount, 0u);
    EXPECT_EQ(negative.reason, Reason::InvalidCount);

    negative = governor.acquire(profileId, std::numeric_limits<std::int64_t>::min());
    EXPECT_EQ(negative.acceptedCount, 0u);
    EXPECT_EQ(negative.reason, Reason::InvalidCount);

    Decision huge = governor.acquire(profileId, std::numeric_limits<std::int64_t>::max());
    EXPECT_TRUE(huge.acceptedCount <= 64u);
    EXPECT_TRUE(huge.reservedBytes <= config.memoryBudgetBytes);
    EXPECT_TRUE(governor.memoryUsedBytes() <= config.memoryBudgetBytes);
    EXPECT_TRUE(governor.memoryPeakBytes() <= config.memoryBudgetBytes);
    governor.release(profileId, huge.acceptedCount);

    AdaptiveEffectQualityGovernor impossibleMemory(Config{});
    const std::uint32_t hugeBytesId = impossibleMemory.registerProfile(
        Profile{Role::Combat, "huge", 10, 10, 0, std::numeric_limits<std::uint64_t>::max()});
    Decision memoryRejected = impossibleMemory.acquire(hugeBytesId, 10);
    EXPECT_EQ(memoryRejected.acceptedCount, 0u);
    EXPECT_EQ(memoryRejected.reason, Reason::MemoryLimit);

    Config badConfig;
    badConfig.hardFrameMs = -1.0;
    badConfig.downP95Ms = 999.0;
    badConfig.recoverP95Ms = 1000.0;
    badConfig.memoryBudgetBytes = 0;
    badConfig.maxTotalInstances = 0;
    AdaptiveEffectQualityGovernor normalized(badConfig);
    EXPECT_NEAR(normalized.configuration().hardFrameMs, 16.0, 1.0e-9);
    EXPECT_TRUE(normalized.configuration().memoryBudgetBytes > 0);
    EXPECT_TRUE(normalized.configuration().maxTotalInstances > 0);
}

struct Batch
{
    double expiresAt;
    std::uint32_t count;
};

void testTrackSynchronization()
{
    Config config;
    config.maxTotalInstances = 64;
    config.memoryBudgetBytes = 4096;

    AdaptiveEffectQualityGovernor governor(config);
    const std::uint32_t profileId = governor.registerProfile(
        Profile{Role::Combat, "sync", 32, 32, 0, 64});

    governor.syncTrackUsage(profileId, 10);
    EXPECT_EQ(governor.activeInstanceCount(), 10u);
    EXPECT_EQ(governor.memoryUsedBytes(), 640ull);

    const Decision decision = governor.acquire(profileId, 100);
    EXPECT_EQ(decision.acceptedCount, 22u);
    EXPECT_EQ(governor.activeInstanceCount(), 32u);
    EXPECT_TRUE(governor.memoryUsedBytes() <= config.memoryBudgetBytes);

    governor.release(profileId, 32);
    EXPECT_EQ(governor.activeInstanceCount(), 0u);
    EXPECT_EQ(governor.memoryUsedBytes(), 0ull);
}

struct Emitter
{
    std::uint32_t profileId;
    double rate;
    double lifetime;
    double carry;
};

void testOneHourBattleSoak()
{
    Config config = Config::lowEnd(256ull * 1024ull);
    config.evaluateIntervalSeconds = 0.2;
    config.statsWindowSeconds = 0.75;
    config.downConfirmSeconds = 0.25;
    config.recoverDwellSeconds = 4.0;
    config.tierCooldownSeconds = 0.5;
    config.downTransitionSeconds = 1.0;
    config.recoverTransitionSeconds = 2.0;
    config.maxTotalInstances = 1200;
    config.memoryBudgetBytes = 256ull * 1024ull;

    AdaptiveEffectQualityGovernor governor(config);
    const std::uint32_t keyId = governor.registerProfile(
        Profile{Role::KeySkill, "key_skill", 240, 240, 0, 128});
    const std::uint32_t combatId = governor.registerProfile(
        Profile{Role::Combat, "combat", 500, 500, 0, 96});
    const std::uint32_t ambientId = governor.registerProfile(
        Profile{Role::Ambient, "ambient", 300, 300, 0, 64});
    const std::uint32_t cosmeticId = governor.registerProfile(
        Profile{Role::Cosmetic, "cosmetic", 300, 300, 0, 48});

    std::array<std::deque<Batch>, 4> queues;
    Emitter emitters[4] = {
        { keyId, 120.0, 0.9, 0.0 },
        { combatId, 420.0, 1.1, 0.0 },
        { ambientId, 180.0, 2.5, 0.0 },
        { cosmeticId, 240.0, 1.6, 0.0 }
    };

    const double dt = 1.0 / 60.0;
    const int totalFrames = g_soakSeconds * 60;
    double timeSeconds = 0.0;
    double maximumSteadyFrameMs = 0.0;
    std::uint64_t steadyFrameViolations = 0;
    std::uint64_t keyRequested = 0;
    std::uint64_t keyAccepted = 0;

    for (int frame = 0; frame < totalFrames; ++frame)
    {
        timeSeconds += dt;

        for (std::uint32_t id = 0; id < 4; ++id)
        {
            while (!queues[id].empty() && queues[id].front().expiresAt <= timeSeconds + 1.0e-9)
            {
                governor.release(id, queues[id].front().count);
                queues[id].pop_front();
            }
        }

        double keyDemand = 0.0;
        for (Emitter &emitter : emitters)
        {
            emitter.carry += emitter.rate * dt;
            const std::uint32_t due = static_cast<std::uint32_t>(std::floor(emitter.carry + 1.0e-9));
            emitter.carry -= static_cast<double>(due);

            if (emitter.profileId == keyId)
            {
                keyDemand += static_cast<double>(due);
                if (frame % 180 == 0)
                    keyDemand += 80.0;
                continue;
            }

            if (due == 0)
                continue;
            const Decision decision = governor.acquire(emitter.profileId, static_cast<std::int64_t>(due));
            if (decision.acceptedCount != 0)
                queues[emitter.profileId].push_back({timeSeconds + emitter.lifetime, decision.acceptedCount});
        }

        if (keyDemand > 0.0)
        {
            const std::int64_t demand = static_cast<std::int64_t>(std::ceil(keyDemand));
            keyRequested += static_cast<std::uint64_t>(demand);
            const Decision keyDecision = governor.acquire(keyId, demand);
            keyAccepted += keyDecision.acceptedCount;
            if (keyDecision.acceptedCount != 0)
                queues[keyId].push_back({timeSeconds + emitters[0].lifetime, keyDecision.acceptedCount});
        }

        const std::uint32_t active = governor.activeInstanceCount();
        const std::uint32_t keyActive = governor.roleUsage(Role::KeySkill).active;
        const double deterministicNoise = 0.18 * std::sin(frame * 0.37) + 0.10 * std::sin(frame * 0.113);
        const double periodicSpike = (frame % 420 < 3) ? 0.6 : 0.0;
        const double simulatedFrameMs = 2.0 + active * 0.012 + keyActive * 0.004 +
            deterministicNoise + periodicSpike;

        governor.observeFrame(simulatedFrameMs, dt);

        if (timeSeconds >= 30.0)
        {
            maximumSteadyFrameMs = std::max(maximumSteadyFrameMs, simulatedFrameMs);
            if (simulatedFrameMs > config.hardFrameMs)
                ++steadyFrameViolations;
        }
    }

    for (int frame = 0; frame < 600; ++frame)
    {
        timeSeconds += dt;
        for (std::uint32_t id = 0; id < 4; ++id)
        {
            while (!queues[id].empty() && queues[id].front().expiresAt <= timeSeconds + 1.0e-9)
            {
                governor.release(id, queues[id].front().count);
                queues[id].pop_front();
            }
        }
        governor.tick(dt);
    }

    const Stats stats = governor.snapshot();
    std::cout << "one-hour soak frames=" << stats.framesObserved
              << " simulated_seconds=" << g_soakSeconds
              << " tier=" << AdaptiveEffectQualityGovernor::tierName(stats.tier)
              << " downshifts=" << stats.downshifts
              << " upshifts=" << stats.upshifts
              << " maxSteadyFrameMs=" << maximumSteadyFrameMs
              << " steadyViolations=" << steadyFrameViolations
              << " active=" << stats.activeInstances
              << " memoryPeak=" << stats.memoryPeakBytes
              << " keyCoverage=" << (keyRequested == 0 ? 0.0 : static_cast<double>(keyAccepted) / keyRequested)
              << '\n';

    EXPECT_EQ(governor.activeInstanceCount(), 0u);
    EXPECT_EQ(governor.memoryUsedBytes(), 0ull);
    EXPECT_EQ(stats.releasedInstances, stats.acceptedInstances);
    EXPECT_TRUE(stats.memoryPeakBytes <= config.memoryBudgetBytes);
    EXPECT_EQ(steadyFrameViolations, 0ull);
    EXPECT_TRUE(maximumSteadyFrameMs <= config.hardFrameMs);
    EXPECT_TRUE(stats.downshifts >= 2u);
    EXPECT_TRUE(keyAccepted * 100 >= keyRequested * 60);
    EXPECT_TRUE(governor.transitions().size() <= 16u);

    for (const Transition &transition : governor.transitions())
    {
        const int from = static_cast<int>(transition.from);
        const int to = static_cast<int>(transition.to);
        EXPECT_TRUE(std::abs(to - from) == 1);
    }
}

int runBenchmark()
{
    Config config = Config::highEnd();
    AdaptiveEffectQualityGovernor governor(config);
    const std::uint32_t effectId = governor.registerProfile(
        Profile{Role::Combat, "benchmark", 10000, 10000, 0, 64});

    const int frames = 3600;
    const int repeats = 8;
    std::uint64_t sink = 0;
    const auto started = std::chrono::steady_clock::now();

    for (int repeat = 0; repeat < repeats; ++repeat)
    {
        for (int frame = 0; frame < frames; ++frame)
        {
            const Decision decision = governor.acquire(effectId, 128);
            sink += decision.acceptedCount;
            governor.release(effectId, decision.acceptedCount);
            governor.recordFrameTime(12.0 + (frame % 7) * 0.1, 1.0 / 60.0);
            governor.tick(1.0 / 60.0);
        }
    }

    const auto finished = std::chrono::steady_clock::now();
    const double elapsedMs = std::chrono::duration<double, std::milli>(finished - started).count();
    const std::uint64_t operations = static_cast<std::uint64_t>(frames) * repeats;
    std::cout << "adaptive benchmark frames=" << operations
              << " elapsed_ms=" << elapsedMs
              << " ns_per_frame=" << elapsedMs * 1.0e6 / static_cast<double>(operations)
              << " sink=" << sink << '\n';

    const auto batchStarted = std::chrono::steady_clock::now();
    for (int i = 0; i < 10000; ++i)
    {
        const Decision decision = governor.acquire(effectId, 1);
        sink += decision.acceptedCount;
        governor.release(effectId, decision.acceptedCount);
    }
    const auto batchFinished = std::chrono::steady_clock::now();
    const double batchMs = std::chrono::duration<double, std::milli>(batchFinished - batchStarted).count();
    std::cout << "10000 acquire/release pairs elapsed_ms=" << batchMs << " sink=" << sink << '\n';
    return g_failures == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; ++i)
    {
        if (std::string(argv[i]) == "--bench")
            return runBenchmark();
        if (std::string(argv[i]) == "--quick")
            g_soakSeconds = 120;
    }

    testPresetsAndHardLimits();
    testKeyPriorityAndReadability();
    testSmoothTransitionsDoNotJump();
    testHysteresisAndRecovery();
    testAdversarialInputsAndMemoryCap();
    testTrackSynchronization();
    testOneHourBattleSoak();

    if (g_failures != 0)
    {
        std::cerr << "adaptive effect quality tests failed: " << g_failures << '\n';
        return 1;
    }

    std::cout << "all adaptive effect quality checks passed\n";
    return 0;
}
