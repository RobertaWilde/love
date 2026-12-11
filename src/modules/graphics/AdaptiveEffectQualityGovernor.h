#ifndef LOVE_GRAPHICS_ADAPTIVE_EFFECT_QUALITY_GOVERNOR_H
#define LOVE_GRAPHICS_ADAPTIVE_EFFECT_QUALITY_GOVERNOR_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <limits>
#include <string>
#include <vector>

namespace love
{
namespace graphics
{

class AdaptiveEffectQualityGovernor
{
public:
    enum class Role : std::uint8_t
    {
        KeySkill = 0,
        Combat = 1,
        Ambient = 2,
        Cosmetic = 3,
        Count = 4
    };

    enum class Tier : std::uint8_t
    {
        High = 0,
        Balanced = 1,
        Low = 2,
        Minimal = 3
    };

    enum class Mode : std::uint8_t
    {
        Automatic = 0,
        Manual = 1
    };

    enum class Reason : std::uint8_t
    {
        None = 0,
        InvalidFrameTime,
        InvalidDeltaTime,
        InvalidProfile,
        InvalidCount,
        FramePressure,
        MemoryPressure,
        Recovery,
        Hold,
        Capacity,
        RoleLimit,
        MemoryLimit,
        PriorityReserve,
        Overflow,
        Manual
    };

    struct TierSettings
    {
        const char *name;
        float countScale;
        float rateScale;
        float keyRetention;
        float visualScale;
        float alphaFloor;
        float contrastGain;
    };

    static constexpr TierSettings kTiers[4] = {
        { "high", 1.00f, 1.00f, 1.00f, 1.00f, 1.00f, 1.00f },
        { "balanced", 0.78f, 0.82f, 0.92f, 1.03f, 0.98f, 1.05f },
        { "low", 0.52f, 0.58f, 0.78f, 1.10f, 0.92f, 1.12f },
        { "minimal", 0.30f, 0.38f, 0.70f, 1.18f, 0.86f, 1.22f }
    };

    struct Config
    {
        double hardFrameMs = 16.0;
        double downP95Ms = 15.0;
        double recoverP95Ms = 11.5;
        double downConfirmSeconds = 0.35;
        double recoverDwellSeconds = 5.0;
        double tierCooldownSeconds = 0.8;
        double evaluateIntervalSeconds = 0.2;
        double statsWindowSeconds = 0.75;
        double downTransitionSeconds = 1.1;
        double recoverTransitionSeconds = 2.4;
        std::uint32_t maxTotalInstances = 2048;
        std::uint64_t memoryBudgetBytes = 32ull * 1024ull * 1024ull;
        std::uint64_t fixedMemoryBytes = 0;
        float memoryPressureRatio = 0.92f;
        Mode mode = Mode::Automatic;
        Tier initialTier = Tier::High;
        bool protectKeyReadability = true;

        static Config highEnd(std::uint64_t memoryBudgetBytes = 64ull * 1024ull * 1024ull)
        {
            Config config;
            config.memoryBudgetBytes = memoryBudgetBytes;
            config.maxTotalInstances = 8192;
            config.downP95Ms = 15.2;
            config.recoverP95Ms = 12.0;
            config.recoverDwellSeconds = 8.0;
            return config;
        }

        static Config lowEnd(std::uint64_t memoryBudgetBytes = 8ull * 1024ull * 1024ull)
        {
            Config config;
            config.hardFrameMs = 16.0;
            config.downP95Ms = 14.6;
            config.recoverP95Ms = 10.8;
            config.downConfirmSeconds = 0.25;
            config.recoverDwellSeconds = 4.0;
            config.tierCooldownSeconds = 0.5;
            config.maxTotalInstances = 1200;
            config.memoryBudgetBytes = memoryBudgetBytes;
            config.downTransitionSeconds = 1.0;
            config.recoverTransitionSeconds = 2.0;
            return config;
        }
    };

    struct Profile
    {
        Role role = Role::Combat;
        std::string name;
        std::uint32_t baseInstances = 64;
        std::uint32_t maxInstances = std::numeric_limits<std::uint32_t>::max();
        std::uint32_t minimumInstances = 0;
        std::uint64_t bytesPerInstance = 128;
    };

    struct Policy
    {
        Tier tier = Tier::High;
        Mode mode = Mode::Automatic;
        float countScale = 1.0f;
        float rateScale = 1.0f;
        float keyRetention = 1.0f;
        float visualScale = 1.0f;
        float alphaFloor = 1.0f;
        float contrastGain = 1.0f;
        bool settled = true;
    };

    struct Decision
    {
        std::uint32_t acceptedCount = 0;
        std::uint64_t rejectedCount = 0;
        std::uint32_t roleCap = 0;
        std::uint32_t totalCap = 0;
        std::uint64_t reservedBytes = 0;
        std::uint64_t memoryUsedAfter = 0;
        Reason reason = Reason::None;
        bool keyProtected = false;
    };

    struct RoleUsage
    {
        std::uint32_t cap = 0;
        std::uint32_t active = 0;
        std::uint64_t bytes = 0;
        float scale = 1.0f;
    };

    struct Transition
    {
        double timeSeconds = 0.0;
        Tier from = Tier::High;
        Tier to = Tier::High;
        Reason reason = Reason::None;
    };

    struct Stats
    {
        std::uint64_t framesObserved = 0;
        std::uint64_t invalidFrameTimes = 0;
        std::uint64_t invalidDeltaTimes = 0;
        std::uint64_t deltaClampedFrames = 0;
        std::uint64_t hardFrameViolations = 0;
        std::uint64_t spawnRequests = 0;
        std::uint64_t acceptedInstances = 0;
        std::uint64_t rejectedInstances = 0;
        std::uint64_t releasedInstances = 0;
        std::uint64_t keyAcceptedInstances = 0;
        std::uint64_t keyRejectedInstances = 0;
        std::uint64_t invalidRequests = 0;
        std::uint64_t profileRejections = 0;
        std::uint64_t negativeCountRejections = 0;
        std::uint64_t capacityRejections = 0;
        std::uint64_t roleLimitRejections = 0;
        std::uint64_t memoryRejections = 0;
        std::uint64_t priorityRejections = 0;
        std::uint64_t overflowRejections = 0;
        std::uint32_t downshifts = 0;
        std::uint32_t upshifts = 0;
        std::uint32_t activeInstances = 0;
        std::uint32_t instancePeak = 0;
        std::uint64_t memoryUsedBytes = 0;
        std::uint64_t memoryPeakBytes = 0;
        Tier tier = Tier::High;
        Mode mode = Mode::Automatic;
        Reason lastReason = Reason::None;
        double lastP95FrameMs = 0.0;
        double lastMaxFrameMs = 0.0;
        double lastAverageFrameMs = 0.0;
    };

    AdaptiveEffectQualityGovernor()
        : AdaptiveEffectQualityGovernor(Config{})
    {
    }

    explicit AdaptiveEffectQualityGovernor(const Config &config)
    {
        configure(config);
    }

    AdaptiveEffectQualityGovernor(const AdaptiveEffectQualityGovernor &) = delete;
    AdaptiveEffectQualityGovernor &operator=(const AdaptiveEffectQualityGovernor &) = delete;

    void configure(const Config &input)
    {
        config_ = normalizeConfig(input);
        profiles_.clear();
        roleActive_.fill(0);
        roleBytes_.fill(0);
        totalActive_ = 0;
        totalBytes_ = 0;
        instancePeak_ = 0;
        memoryPeakDynamicBytes_ = 0;
        frameSamples_.clear();
        sampleWindowSeconds_ = 0.0;
        transitions_.clear();
        timeSeconds_ = 0.0;
        evaluationAccumulator_ = 0.0;
        pressureTimer_ = 0.0;
        recoveryTimer_ = 0.0;
        cooldownSeconds_ = 0.0;
        transitionDirection_ = 0;
        tier_ = config_.initialTier;
        mode_ = config_.mode;
        applyTierEnvelopeImmediately();
        stats_ = Stats{};
        stats_.tier = tier_;
        stats_.mode = mode_;
        lastReason_ = Reason::None;
        lastP95Ms_ = lastMaxMs_ = lastAverageMs_ = 0.0;
    }

    std::uint32_t registerProfile(Profile profile)
    {
        normalizeProfile(profile);
        ProfileState state;
        state.profile = std::move(profile);
        profiles_.push_back(std::move(state));
        return static_cast<std::uint32_t>(profiles_.size() - 1);
    }

    std::uint32_t profileCount() const
    {
        return static_cast<std::uint32_t>(profiles_.size());
    }

    const Profile &profile(std::uint32_t id) const
    {
        return profiles_[id].profile;
    }

    void setAutomatic()
    {
        mode_ = Mode::Automatic;
        pressureTimer_ = 0.0;
        recoveryTimer_ = 0.0;
        stats_.mode = mode_;
    }

    void setManualTier(Tier tier)
    {
        mode_ = Mode::Manual;
        changeTier(tier, Reason::Manual, false);
        stats_.mode = mode_;
    }

    Tier tier() const
    {
        return tier_;
    }

    const Config &configuration() const
    {
        return config_;
    }

    Mode mode() const
    {
        return mode_;
    }

    Policy policy() const
    {
        Policy result;
        result.tier = tier_;
        result.mode = mode_;
        result.countScale = countScale_;
        result.rateScale = rateScale_;
        result.keyRetention = keyRetention_;
        result.visualScale = visualScale_;
        result.alphaFloor = alphaFloor_;
        result.contrastGain = contrastGain_;
        result.settled = envelopeSettled();
        return result;
    }

    RoleUsage roleUsage(Role role) const
    {
        const std::size_t index = static_cast<std::size_t>(role);
        RoleUsage usage;
        usage.active = roleActive_[index];
        usage.bytes = roleBytes_[index];
        usage.scale = role == Role::KeySkill ? keyRetention_ : countScale_;
        usage.cap = roleCapForRole(role);
        return usage;
    }

    void recordFrameTime(double frameTimeMs, double deltaSeconds = 1.0 / 60.0)
    {
        ++stats_.framesObserved;
        if (!std::isfinite(frameTimeMs) || frameTimeMs < 0.0)
        {
            ++stats_.invalidFrameTimes;
            lastReason_ = Reason::InvalidFrameTime;
            stats_.lastReason = lastReason_;
            return;
        }

        const double safeDelta = std::isfinite(deltaSeconds) && deltaSeconds >= 0.0 ? deltaSeconds : 1.0 / 60.0;
        frameSamples_.push_back({ frameTimeMs, safeDelta });
        sampleWindowSeconds_ += safeDelta;

        while (frameSamples_.size() > kMaximumSamples)
        {
            sampleWindowSeconds_ -= frameSamples_.front().deltaSeconds;
            frameSamples_.pop_front();
        }

        while (frameSamples_.size() > 1 && sampleWindowSeconds_ > config_.statsWindowSeconds)
        {
            sampleWindowSeconds_ -= frameSamples_.front().deltaSeconds;
            frameSamples_.pop_front();
        }

        if (frameTimeMs >= config_.hardFrameMs)
            ++stats_.hardFrameViolations;
    }

    void observeFrame(double frameTimeMs, double deltaSeconds)
    {
        recordFrameTime(frameTimeMs, deltaSeconds);
        tick(deltaSeconds);
    }

    void tick(double deltaSeconds)
    {
        if (!std::isfinite(deltaSeconds) || deltaSeconds < 0.0)
        {
            ++stats_.invalidDeltaTimes;
            lastReason_ = Reason::InvalidDeltaTime;
            stats_.lastReason = lastReason_;
            return;
        }

        double dt = deltaSeconds;
        if (dt > 0.25)
        {
            dt = 0.25;
            ++stats_.deltaClampedFrames;
        }

        timeSeconds_ += dt;
        cooldownSeconds_ = std::max(0.0, cooldownSeconds_ - dt);
        advanceEnvelope(dt);

        evaluationAccumulator_ += dt;
        while (evaluationAccumulator_ + 1e-12 >= config_.evaluateIntervalSeconds)
        {
            const double interval = std::min(evaluationAccumulator_, config_.evaluateIntervalSeconds);
            evaluationAccumulator_ = std::max(0.0, evaluationAccumulator_ - interval);
            evaluatePressure(interval);
        }
    }

    Decision acquire(std::uint32_t profileId, std::int64_t requestedCount)
    {
        ++stats_.spawnRequests;
        Decision decision;
        decision.totalCap = config_.maxTotalInstances;

        if (profileId >= profiles_.size())
        {
            ++stats_.profileRejections;
            ++stats_.invalidRequests;
            return rejectDecision(decision, Reason::InvalidProfile, 0);
        }

        if (requestedCount < 0)
        {
            ++stats_.negativeCountRejections;
            ++stats_.invalidRequests;
            const std::uint64_t negativeMagnitude = static_cast<std::uint64_t>(
                -static_cast<std::uint64_t>(requestedCount));
            return rejectDecision(decision, Reason::InvalidCount, negativeMagnitude);
        }

        ProfileState &state = profiles_[profileId];
        const Profile &profile = state.profile;
        const Role role = profile.role;
        const bool keyProtected = role == Role::KeySkill && config_.protectKeyReadability;
        decision.keyProtected = keyProtected;

        const std::uint32_t roleCap = roleCapForProfile(profile);
        decision.roleCap = roleCap;

        const std::uint32_t roleRoom = roleCap > state.activeCount ? roleCap - state.activeCount : 0;
        const std::uint32_t globalRoom = config_.maxTotalInstances > totalActive_
            ? config_.maxTotalInstances - totalActive_
            : 0;

        const std::uint64_t usedBytes = memoryUsedBytes();
        const std::uint64_t memoryRoom = config_.memoryBudgetBytes > usedBytes
            ? config_.memoryBudgetBytes - usedBytes
            : 0;
        const std::uint32_t memoryCountRoom = profile.bytesPerInstance == 0
            ? std::numeric_limits<std::uint32_t>::max()
            : static_cast<std::uint32_t>(std::min<std::uint64_t>(
                memoryRoom / profile.bytesPerInstance,
                std::numeric_limits<std::uint32_t>::max()));

        std::uint32_t priorityRoom = globalRoom;
        std::uint64_t priorityMemoryRoom = memoryRoom;
        if (role != Role::KeySkill)
        {
            std::uint64_t reservedInstances = 0;
            std::uint64_t reservedBytes = 0;
            for (const ProfileState &keyState : profiles_)
            {
                if (keyState.profile.role != Role::KeySkill)
                    continue;
                const std::uint32_t keyCap = roleCapForProfile(keyState.profile);
                if (keyCap > keyState.activeCount)
                {
                    const std::uint64_t reserveCount = keyCap - keyState.activeCount;
                    reservedInstances += reserveCount;
                    reservedBytes += reserveCount * keyState.profile.bytesPerInstance;
                }
            }

            priorityRoom = reservedInstances >= globalRoom
                ? 0
                : globalRoom - static_cast<std::uint32_t>(reservedInstances);
            priorityMemoryRoom = reservedBytes >= memoryRoom ? 0 : memoryRoom - reservedBytes;
            const std::uint32_t priorityMemoryCount = profile.bytesPerInstance == 0
                ? std::numeric_limits<std::uint32_t>::max()
                : static_cast<std::uint32_t>(std::min<std::uint64_t>(
                    priorityMemoryRoom / profile.bytesPerInstance,
                    std::numeric_limits<std::uint32_t>::max()));
            priorityRoom = std::min(priorityRoom, priorityMemoryCount);
        }

        std::uint64_t requested = static_cast<std::uint64_t>(requestedCount);
        std::uint32_t granted = static_cast<std::uint32_t>(std::min<std::uint64_t>(requested, roleRoom));
        granted = std::min(granted, globalRoom);
        granted = std::min(granted, priorityRoom);
        granted = std::min(granted, memoryCountRoom);

        std::uint64_t byteCost = 0;
        if (granted != 0 && profile.bytesPerInstance != 0)
        {
            if (granted > std::numeric_limits<std::uint64_t>::max() / profile.bytesPerInstance)
            {
                ++stats_.overflowRejections;
                ++stats_.invalidRequests;
                return rejectDecision(decision, Reason::Overflow, requested);
            }
            byteCost = static_cast<std::uint64_t>(granted) * profile.bytesPerInstance;
            if (byteCost > memoryRoom)
            {
                ++stats_.memoryRejections;
                accountRejection(Reason::MemoryLimit, requested, keyProtected);
                return rejectDecision(decision, Reason::MemoryLimit, requested);
            }
        }

        Reason reason = Reason::None;
        if (requested > granted)
        {
            if (memoryCountRoom <= granted || (role != Role::KeySkill && priorityMemoryRoom == 0))
                reason = Reason::MemoryLimit;
            else if (roleRoom <= granted)
                reason = Reason::RoleLimit;
            else if (globalRoom <= granted)
                reason = Reason::Capacity;
            else
                reason = Reason::PriorityReserve;

            accountRejection(reason, requested - granted, keyProtected);
        }

        state.activeCount += granted;
        state.activeBytes += byteCost;
        roleActive_[static_cast<std::size_t>(role)] += granted;
        roleBytes_[static_cast<std::size_t>(role)] += byteCost;
        totalActive_ += granted;
        totalBytes_ += byteCost;

        instancePeak_ = std::max(instancePeak_, totalActive_);
        memoryPeakDynamicBytes_ = std::max(memoryPeakDynamicBytes_, totalBytes_);
        stats_.acceptedInstances += granted;
        if (keyProtected)
            stats_.keyAcceptedInstances += granted;

        decision.acceptedCount = granted;
        decision.rejectedCount = requested - granted;
        decision.reservedBytes = byteCost;
        decision.memoryUsedAfter = memoryUsedBytes();
        decision.reason = reason;
        lastReason_ = reason;
        stats_.lastReason = reason;
        return decision;
    }

    void release(std::uint32_t profileId, std::uint32_t count)
    {
        if (count == 0 || profileId >= profiles_.size())
            return;

        ProfileState &state = profiles_[profileId];
        const std::uint32_t released = std::min(count, state.activeCount);
        const std::uint64_t bytes = static_cast<std::uint64_t>(released) * state.profile.bytesPerInstance;
        const std::size_t roleIndex = static_cast<std::size_t>(state.profile.role);

        state.activeCount -= released;
        state.activeBytes -= std::min(bytes, state.activeBytes);
        roleActive_[roleIndex] -= std::min(released, roleActive_[roleIndex]);
        roleBytes_[roleIndex] -= std::min(bytes, roleBytes_[roleIndex]);
        totalActive_ -= std::min(released, totalActive_);
        totalBytes_ -= std::min(bytes, totalBytes_);
        stats_.releasedInstances += released;
    }

    void resetLedger()
    {
        for (ProfileState &state : profiles_)
        {
            state.activeCount = 0;
            state.activeBytes = 0;
        }
        roleActive_.fill(0);
        roleBytes_.fill(0);
        totalActive_ = 0;
        totalBytes_ = 0;
    }

    void syncTrackUsage(std::uint32_t profileId, std::uint32_t activeCount)
    {
        if (profileId >= profiles_.size())
            return;

        ProfileState &state = profiles_[profileId];
        std::uint32_t count = std::min(activeCount, config_.maxTotalInstances);
        count = std::min(count, state.profile.maxInstances);
        state.activeCount = count;
        state.activeBytes = static_cast<std::uint64_t>(count) * state.profile.bytesPerInstance;
        recomputeUsage();

        instancePeak_ = std::max(instancePeak_, totalActive_);
        memoryPeakDynamicBytes_ = std::max(memoryPeakDynamicBytes_, totalBytes_);
    }

    void resetStatistics()
    {
        stats_ = Stats{};
        stats_.tier = tier_;
        stats_.mode = mode_;
        lastReason_ = Reason::None;
        stats_.lastReason = Reason::None;
    }

    std::uint32_t activeInstanceCount() const
    {
        return totalActive_;
    }

    std::uint64_t memoryUsedBytes() const
    {
        return config_.fixedMemoryBytes + totalBytes_;
    }

    std::uint64_t memoryPeakBytes() const
    {
        return config_.fixedMemoryBytes + memoryPeakDynamicBytes_;
    }

    const std::deque<Transition> &transitions() const
    {
        return transitions_;
    }

    Stats snapshot() const
    {
        Stats result = stats_;
        result.activeInstances = totalActive_;
        result.instancePeak = instancePeak_;
        result.memoryUsedBytes = memoryUsedBytes();
        result.memoryPeakBytes = memoryPeakBytes();
        result.tier = tier_;
        result.mode = mode_;
        result.lastReason = lastReason_;
        result.lastP95FrameMs = lastP95Ms_;
        result.lastMaxFrameMs = lastMaxMs_;
        result.lastAverageFrameMs = lastAverageMs_;
        return result;
    }

    static const char *tierName(Tier tier)
    {
        return kTiers[static_cast<std::size_t>(tier)].name;
    }

    static const char *roleName(Role role)
    {
        switch (role)
        {
        case Role::KeySkill: return "key_skill";
        case Role::Combat: return "combat";
        case Role::Ambient: return "ambient";
        case Role::Cosmetic: return "cosmetic";
        case Role::Count: break;
        }
        return "unknown";
    }

    static const char *reasonName(Reason reason)
    {
        switch (reason)
        {
        case Reason::None: return "none";
        case Reason::InvalidFrameTime: return "invalid_frame_time";
        case Reason::InvalidDeltaTime: return "invalid_delta_time";
        case Reason::InvalidProfile: return "invalid_profile";
        case Reason::InvalidCount: return "invalid_count";
        case Reason::FramePressure: return "frame_pressure";
        case Reason::MemoryPressure: return "memory_pressure";
        case Reason::Recovery: return "recovery";
        case Reason::Hold: return "hold";
        case Reason::Capacity: return "capacity";
        case Reason::RoleLimit: return "role_limit";
        case Reason::MemoryLimit: return "memory_limit";
        case Reason::PriorityReserve: return "priority_reserve";
        case Reason::Overflow: return "overflow";
        case Reason::Manual: return "manual";
        }
        return "unknown";
    }

private:
    struct FrameSample
    {
        double frameTimeMs;
        double deltaSeconds;
    };

    struct ProfileState
    {
        Profile profile;
        std::uint32_t activeCount = 0;
        std::uint64_t activeBytes = 0;
    };

    static constexpr std::size_t kMaximumSamples = 512;
    static constexpr std::size_t kMaximumTransitions = 128;

    Config normalizeConfig(Config input) const
    {
        if (!std::isfinite(input.hardFrameMs) || input.hardFrameMs < 1.0 || input.hardFrameMs > 1000.0)
            input.hardFrameMs = 16.0;
        if (!std::isfinite(input.downP95Ms) || input.downP95Ms < 1.0 || input.downP95Ms > input.hardFrameMs)
            input.downP95Ms = std::min(15.0, input.hardFrameMs - 0.5);
        if (!std::isfinite(input.recoverP95Ms) || input.recoverP95Ms < 0.0 || input.recoverP95Ms > input.downP95Ms)
            input.recoverP95Ms = std::max(0.0, input.downP95Ms - 3.5);

        input.downConfirmSeconds = clampFinite(input.downConfirmSeconds, 0.0, 30.0, 0.35);
        input.recoverDwellSeconds = clampFinite(input.recoverDwellSeconds, 0.0, 300.0, 5.0);
        input.tierCooldownSeconds = clampFinite(input.tierCooldownSeconds, 0.0, 60.0, 0.8);
        input.evaluateIntervalSeconds = clampFinite(input.evaluateIntervalSeconds, 0.01, 2.0, 0.2);
        input.statsWindowSeconds = clampFinite(input.statsWindowSeconds, 0.1, 10.0, 0.75);
        input.downTransitionSeconds = clampFinite(input.downTransitionSeconds, 0.05, 10.0, 1.1);
        input.recoverTransitionSeconds = clampFinite(input.recoverTransitionSeconds, 0.05, 20.0, 2.4);

        if (input.maxTotalInstances == 0 || input.maxTotalInstances > 100000000u)
            input.maxTotalInstances = 2048;
        if (input.memoryBudgetBytes == 0 || input.memoryBudgetBytes > (1ull << 60))
            input.memoryBudgetBytes = 32ull * 1024ull * 1024ull;
        if (input.fixedMemoryBytes > input.memoryBudgetBytes)
            input.fixedMemoryBytes = 0;
        if (!std::isfinite(input.memoryPressureRatio) || input.memoryPressureRatio < 0.5f || input.memoryPressureRatio > 1.0f)
            input.memoryPressureRatio = 0.92f;
        if (static_cast<std::uint8_t>(input.initialTier) > static_cast<std::uint8_t>(Tier::Minimal))
            input.initialTier = Tier::High;
        if (static_cast<std::uint8_t>(input.mode) > static_cast<std::uint8_t>(Mode::Manual))
            input.mode = Mode::Automatic;
        return input;
    }

    static double clampFinite(double value, double low, double high, double fallback)
    {
        if (!std::isfinite(value))
            return fallback;
        return std::clamp(value, low, high);
    }

    static void normalizeProfile(Profile &profile)
    {
        if (static_cast<std::uint8_t>(profile.role) >= static_cast<std::uint8_t>(Role::Count))
            profile.role = Role::Combat;
        if (profile.name.empty())
            profile.name = roleName(profile.role);
        if (profile.baseInstances == 0)
            profile.baseInstances = 1;
        if (profile.maxInstances == 0)
            profile.maxInstances = std::numeric_limits<std::uint32_t>::max();
        profile.maxInstances = std::max(profile.maxInstances, profile.baseInstances);
    }

    void applyTierEnvelopeImmediately()
    {
        const TierSettings &settings = kTiers[static_cast<std::size_t>(tier_)];
        countScale_ = settings.countScale;
        rateScale_ = settings.rateScale;
        keyRetention_ = settings.keyRetention;
        visualScale_ = settings.visualScale;
        alphaFloor_ = settings.alphaFloor;
        contrastGain_ = settings.contrastGain;
    }

    bool envelopeSettled() const
    {
        const TierSettings &target = kTiers[static_cast<std::size_t>(tier_)];
        constexpr float epsilon = 1.0e-4f;
        return std::abs(countScale_ - target.countScale) < epsilon &&
               std::abs(rateScale_ - target.rateScale) < epsilon &&
               std::abs(keyRetention_ - target.keyRetention) < epsilon &&
               std::abs(visualScale_ - target.visualScale) < epsilon &&
               std::abs(alphaFloor_ - target.alphaFloor) < epsilon &&
               std::abs(contrastGain_ - target.contrastGain) < epsilon;
    }

    void advanceEnvelope(double dt)
    {
        const TierSettings &target = kTiers[static_cast<std::size_t>(tier_)];
        const double duration = transitionDirection_ >= 0
            ? config_.downTransitionSeconds
            : config_.recoverTransitionSeconds;
        const float maximumStep = static_cast<float>(dt / std::max(0.05, duration));

        countScale_ = approach(countScale_, target.countScale, maximumStep);
        rateScale_ = approach(rateScale_, target.rateScale, maximumStep);
        keyRetention_ = approach(keyRetention_, target.keyRetention, maximumStep);
        visualScale_ = approach(visualScale_, target.visualScale, maximumStep);
        alphaFloor_ = approach(alphaFloor_, target.alphaFloor, maximumStep);
        contrastGain_ = approach(contrastGain_, target.contrastGain, maximumStep);

        if (envelopeSettled())
        {
            applyTierEnvelopeImmediately();
            transitionDirection_ = 0;
        }
    }

    static float approach(float current, float target, float maximumDelta)
    {
        if (maximumDelta >= 1.0f)
            return target;
        if (current < target)
            return std::min(target, current + maximumDelta);
        if (current > target)
            return std::max(target, current - maximumDelta);
        return target;
    }

    void evaluatePressure(double interval)
    {
        const FrameWindow window = computeFrameWindow();
        lastP95Ms_ = window.p95;
        lastMaxMs_ = window.maximum;
        lastAverageMs_ = window.average;

        if (mode_ == Mode::Manual)
            return;

        const double memoryRatio = static_cast<double>(memoryUsedBytes()) /
            static_cast<double>(std::max<std::uint64_t>(1, config_.memoryBudgetBytes));
        const bool framePressure = window.p95 >= config_.downP95Ms;
        const bool memoryPressure = memoryRatio >= static_cast<double>(config_.memoryPressureRatio);
        const bool recoveryCondition = window.p95 <= config_.recoverP95Ms &&
            memoryRatio < static_cast<double>(config_.memoryPressureRatio);

        if (framePressure || memoryPressure)
        {
            recoveryTimer_ = 0.0;
            pressureTimer_ += interval;
            const Reason pressureReason = memoryPressure ? Reason::MemoryPressure : Reason::FramePressure;
            if (tier_ != Tier::Minimal && cooldownSeconds_ <= 0.0 &&
                pressureTimer_ + 1e-12 >= config_.downConfirmSeconds)
            {
                changeTier(static_cast<Tier>(static_cast<std::uint8_t>(tier_) + 1), pressureReason, true);
                pressureTimer_ = 0.0;
            }
            else
            {
                lastReason_ = Reason::Hold;
                stats_.lastReason = lastReason_;
            }
        }
        else if (recoveryCondition)
        {
            pressureTimer_ = 0.0;
            recoveryTimer_ += interval;
            if (tier_ != Tier::High && cooldownSeconds_ <= 0.0 &&
                recoveryTimer_ + 1e-12 >= config_.recoverDwellSeconds)
            {
                changeTier(static_cast<Tier>(static_cast<std::uint8_t>(tier_) - 1), Reason::Recovery, true);
                recoveryTimer_ = 0.0;
            }
            else
            {
                lastReason_ = Reason::Hold;
                stats_.lastReason = lastReason_;
            }
        }
        else
        {
            pressureTimer_ = 0.0;
            recoveryTimer_ = 0.0;
            lastReason_ = Reason::Hold;
            stats_.lastReason = lastReason_;
        }
    }

    struct FrameWindow
    {
        double p95 = 0.0;
        double maximum = 0.0;
        double average = 0.0;
    };

    FrameWindow computeFrameWindow() const
    {
        FrameWindow window;
        if (frameSamples_.empty())
            return window;

        std::vector<double> values;
        values.reserve(frameSamples_.size());
        double sum = 0.0;
        for (const FrameSample &sample : frameSamples_)
        {
            values.push_back(sample.frameTimeMs);
            sum += sample.frameTimeMs;
        }

        std::sort(values.begin(), values.end());
        const std::size_t index = static_cast<std::size_t>(
            std::ceil(0.95 * static_cast<double>(values.size()) + 1e-9)) - 1;
        window.p95 = values[std::min(index, values.size() - 1)];
        window.maximum = values.back();
        window.average = sum / static_cast<double>(values.size());
        return window;
    }

    void changeTier(Tier next, Reason reason, bool automaticStep)
    {
        const Tier old = tier_;
        if (next == old)
            return;

        const int oldIndex = static_cast<int>(old);
        const int nextIndex = static_cast<int>(next);
        if (nextIndex < 0 || nextIndex > static_cast<int>(Tier::Minimal))
            return;

        tier_ = next;
        transitionDirection_ = nextIndex > oldIndex ? 1 : -1;
        if (automaticStep)
            cooldownSeconds_ = config_.tierCooldownSeconds;
        else
            cooldownSeconds_ = 0.0;

        if (nextIndex > oldIndex)
            ++stats_.downshifts;
        else
            ++stats_.upshifts;

        Transition transition;
        transition.timeSeconds = timeSeconds_;
        transition.from = old;
        transition.to = next;
        transition.reason = reason;
        transitions_.push_back(transition);
        if (transitions_.size() > kMaximumTransitions)
            transitions_.pop_front();

        lastReason_ = reason;
        stats_.lastReason = reason;
    }

    std::uint32_t roleCapForProfile(const Profile &profile) const
    {
        const Policy current = policy();
        const float scale = profile.role == Role::KeySkill && config_.protectKeyReadability
            ? current.keyRetention
            : current.countScale;
        const double scaled = static_cast<double>(profile.baseInstances) *
            std::clamp(static_cast<double>(scale), 0.0, 1.0) + 1.0e-6;
        const double integerTolerance = 1.0e-6 * std::max(1.0, scaled);
        std::uint32_t cap = static_cast<std::uint32_t>(std::min<double>(
            std::floor(scaled + integerTolerance),
            static_cast<double>(std::numeric_limits<std::uint32_t>::max())));
        cap = std::max(cap, profile.minimumInstances);
        cap = std::min(cap, profile.maxInstances);
        cap = std::min(cap, config_.maxTotalInstances);
        return cap;
    }

    std::uint32_t roleCapForRole(Role role) const
    {
        std::uint32_t cap = 0;
        for (const ProfileState &state : profiles_)
        {
            if (state.profile.role == role)
                cap = std::max(cap, roleCapForProfile(state.profile));
        }
        return cap;
    }

    Decision rejectDecision(Decision &decision, Reason reason, std::uint64_t rejected)
    {
        decision.reason = reason;
        decision.rejectedCount = rejected;
        decision.memoryUsedAfter = memoryUsedBytes();
        lastReason_ = reason;
        stats_.lastReason = reason;
        return decision;
    }

    void accountRejection(Reason reason, std::uint64_t rejected, bool keyProtected)
    {
        stats_.rejectedInstances += rejected;
        if (keyProtected)
            stats_.keyRejectedInstances += rejected;
        switch (reason)
        {
        case Reason::Capacity: ++stats_.capacityRejections; break;
        case Reason::RoleLimit: ++stats_.roleLimitRejections; break;
        case Reason::MemoryLimit: ++stats_.memoryRejections; break;
        case Reason::PriorityReserve: ++stats_.priorityRejections; break;
        case Reason::Overflow: ++stats_.overflowRejections; break;
        default: break;
        }
    }

    void recomputeUsage()
    {
        roleActive_.fill(0);
        roleBytes_.fill(0);
        totalActive_ = 0;
        totalBytes_ = 0;

        for (const ProfileState &state : profiles_)
        {
            const std::size_t roleIndex = static_cast<std::size_t>(state.profile.role);
            roleActive_[roleIndex] += state.activeCount;
            roleBytes_[roleIndex] += state.activeBytes;
            totalActive_ += state.activeCount;
            totalBytes_ += state.activeBytes;
        }
    }

    Config config_;
    std::vector<ProfileState> profiles_;
    std::array<std::uint32_t, static_cast<std::size_t>(Role::Count)> roleActive_{};
    std::array<std::uint64_t, static_cast<std::size_t>(Role::Count)> roleBytes_{};
    std::uint32_t totalActive_ = 0;
    std::uint64_t totalBytes_ = 0;
    std::uint32_t instancePeak_ = 0;
    std::uint64_t memoryPeakDynamicBytes_ = 0;

    std::deque<FrameSample> frameSamples_;
    double sampleWindowSeconds_ = 0.0;

    std::deque<Transition> transitions_;

    double timeSeconds_ = 0.0;
    double evaluationAccumulator_ = 0.0;
    double pressureTimer_ = 0.0;
    double recoveryTimer_ = 0.0;
    double cooldownSeconds_ = 0.0;
    int transitionDirection_ = 0;

    Tier tier_ = Tier::High;
    Mode mode_ = Mode::Automatic;
    float countScale_ = 1.0f;
    float rateScale_ = 1.0f;
    float keyRetention_ = 1.0f;
    float visualScale_ = 1.0f;
    float alphaFloor_ = 1.0f;
    float contrastGain_ = 1.0f;

    double lastP95Ms_ = 0.0;
    double lastMaxMs_ = 0.0;
    double lastAverageMs_ = 0.0;
    Reason lastReason_ = Reason::None;
    Stats stats_;
};

} // namespace graphics
} // namespace love

#endif
