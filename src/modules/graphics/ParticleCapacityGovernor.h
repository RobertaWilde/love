#ifndef LOVE_GRAPHICS_PARTICLE_CAPACITY_GOVERNOR_H
#define LOVE_GRAPHICS_PARTICLE_CAPACITY_GOVERNOR_H

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>

namespace love
{
namespace graphics
{

class ParticleCapacityGovernor
{
public:
	enum class Profile : std::uint8_t
	{
		High,
		Balanced,
		Low,
		Custom
	};

	enum class Reason : std::uint8_t
	{
		None,
		InvalidCount,
		InvalidTimeStep,
		InvalidRate,
		InvalidLifetime,
		Capacity,
		ProfileLimit,
		NotConfigured,
		Overflow
	};

	struct Config
	{
		std::uint32_t hardCapacity = 1024;
		std::uint32_t profileCapacity = 0;
		Profile profile = Profile::High;
		float lowCapacityScale = 0.5f;
		float smoothingRate = 6.0f;

		static Config high(std::uint32_t hardCapacity)
		{
			Config config;
			config.hardCapacity = hardCapacity;
			config.profile = Profile::High;
			config.profileCapacity = hardCapacity;
			return config;
		}

		static Config balanced(std::uint32_t hardCapacity)
		{
			return withScale(hardCapacity, Profile::Balanced, 0.75f);
		}

		static Config low(std::uint32_t hardCapacity, float scale = 0.5f)
		{
			return withScale(hardCapacity, Profile::Low, scale);
		}

		static Config withScale(std::uint32_t hardCapacity, Profile profile, float scale)
		{
			Config config;
			config.hardCapacity = hardCapacity;
			config.profile = profile;
			config.lowCapacityScale = scale;
			config.profileCapacity = scaledCapacity(hardCapacity, scale);
			return config;
		}

		static std::uint32_t scaledCapacity(std::uint32_t hardCapacity, float scale)
		{
			float safeScale = std::isfinite(scale) ? std::clamp(scale, 0.0f, 1.0f) : 0.5f;
			std::uint64_t value = static_cast<std::uint64_t>(hardCapacity) * static_cast<double>(safeScale);
			return static_cast<std::uint32_t>(std::max<std::uint64_t>(1, value));
		}
	};

	struct LifetimeRange
	{
		float min = 0.0f;
		float max = 0.0f;
	};

	struct FrameRequest
	{
		double deltaTime = 0.0;
		double emissionRate = 0.0;
		LifetimeRange lifetime;
	};

	struct Decision
	{
		std::uint64_t requested = 0;
		std::uint32_t accepted = 0;
		std::uint64_t rejected = 0;
		Reason reason = Reason::None;
	};

	struct FramePlan : Decision
	{
		std::uint64_t due = 0;
		double carrySeconds = 0.0;
	};

	struct Stats
	{
		std::uint64_t requests = 0;
		std::uint64_t acceptedParticles = 0;
		std::uint64_t rejectedParticles = 0;
		std::uint64_t releasedParticles = 0;
		std::uint64_t invalidRequests = 0;
		std::uint64_t invalidLifetimeRequests = 0;
		std::uint64_t capacityRejectedParticles = 0;
		std::uint64_t profileRejectedParticles = 0;
		std::uint64_t invalidTimeSteps = 0;
		std::uint64_t invalidRates = 0;
		std::uint64_t rateClampedRequests = 0;
		std::uint64_t deltaTimeClampedRequests = 0;
		std::uint64_t configClampedRequests = 0;
		std::uint32_t used = 0;
		std::uint32_t hardCapacity = 0;
		std::uint32_t targetCapacity = 0;
		std::uint32_t effectiveCapacity = 0;
		Profile profile = Profile::High;
		Reason lastReason = Reason::None;
		std::uint64_t lastRejectedCount = 0;
	};

	static constexpr std::uint32_t kDefaultHardCapacity = 1024;
	static constexpr std::uint32_t kMaximumHardCapacity = 1'000'000'000u;
	static constexpr double kMaximumEmissionRate = 1'000'000.0;
	static constexpr double kMaximumDeltaTime = 1.0;

	ParticleCapacityGovernor()
		: ParticleCapacityGovernor(Config::high(kDefaultHardCapacity))
	{
	}

	explicit ParticleCapacityGovernor(const Config &config)
	{
		configure(config);
	}

	ParticleCapacityGovernor(const ParticleCapacityGovernor &) = delete;
	ParticleCapacityGovernor &operator=(const ParticleCapacityGovernor &) = delete;

	bool configure(const Config &input)
	{
		Config config = input;
		bool clamped = false;
		const std::uint32_t previousHardCapacity = hardCapacity_.load(std::memory_order_relaxed);

		if (config.hardCapacity == 0)
		{
			config.hardCapacity = 1;
			clamped = true;
		}
		else if (config.hardCapacity > kMaximumHardCapacity)
		{
			config.hardCapacity = kMaximumHardCapacity;
			clamped = true;
		}

		if (!std::isfinite(config.lowCapacityScale) || config.lowCapacityScale <= 0.0f || config.lowCapacityScale > 1.0f)
		{
			config.lowCapacityScale = 0.5f;
			clamped = true;
		}

		if (!std::isfinite(config.smoothingRate) || config.smoothingRate < 0.0f || config.smoothingRate > 1000.0f)
		{
			config.smoothingRate = 6.0f;
			clamped = true;
		}

		std::uint32_t target = config.profileCapacity;
		switch (config.profile)
		{
		case Profile::High:
			target = config.hardCapacity;
			break;
		case Profile::Balanced:
			target = Config::scaledCapacity(config.hardCapacity, 0.75f);
			break;
		case Profile::Low:
			target = Config::scaledCapacity(config.hardCapacity, config.lowCapacityScale);
			break;
		case Profile::Custom:
		default:
			if (target == 0)
				target = config.hardCapacity;
			break;
		}

		if (target == 0)
			target = 1;
		if (target > config.hardCapacity)
			target = config.hardCapacity;

		hardCapacity_.store(config.hardCapacity, std::memory_order_relaxed);
		targetCapacity_.store(target, std::memory_order_relaxed);
		profile_.store(static_cast<std::uint8_t>(config.profile), std::memory_order_relaxed);
		smoothingRate_.store(config.smoothingRate, std::memory_order_relaxed);
		lowCapacityScale_.store(config.lowCapacityScale, std::memory_order_relaxed);

		const std::uint64_t targetQ = static_cast<std::uint64_t>(target) * kFixedPointScale;
		const std::uint64_t previousQ = smoothCapacityQ16_.load(std::memory_order_relaxed);
		std::uint64_t nextQ = targetQ;
		const bool hardCapacityChanged = previousHardCapacity != config.hardCapacity;
		if (!hardCapacityChanged && previousQ != 0 && targetQ > previousQ)
			nextQ = previousQ;
		smoothCapacityQ16_.store(nextQ, std::memory_order_relaxed);

		if (clamped)
			configClampedRequests_.fetch_add(1, std::memory_order_relaxed);

		return true;
	}

	void setProfile(Profile profile, float lowScale = -1.0f)
	{
		Config config = currentConfig();
		config.profile = profile;
		if (std::isfinite(lowScale) && lowScale >= 0.0f && lowScale <= 1.0f)
			config.lowCapacityScale = lowScale;
		configure(config);
	}

	Config currentConfig() const
	{
		Config config;
		config.hardCapacity = hardCapacity_.load(std::memory_order_relaxed);
		config.profileCapacity = targetCapacity_.load(std::memory_order_relaxed);
		config.profile = static_cast<Profile>(profile_.load(std::memory_order_relaxed));
		config.lowCapacityScale = lowCapacityScale_.load(std::memory_order_relaxed);
		config.smoothingRate = smoothingRate_.load(std::memory_order_relaxed);
		return config;
	}

	static bool isValidLifetime(float min, float max)
	{
		return std::isfinite(min) && std::isfinite(max) && min >= 0.0f && max >= 0.0f;
	}

	Decision admit(std::int64_t requestedCount, float lifetimeMin = 0.0f, float lifetimeMax = 0.0f)
	{
		requests_.fetch_add(1, std::memory_order_relaxed);

		if (!isValidLifetime(lifetimeMin, lifetimeMax))
			return rejectInvalid(Reason::InvalidLifetime, 0);

		if (requestedCount < 0)
			return rejectInvalid(Reason::InvalidCount, 0);

		const std::uint64_t requested = static_cast<std::uint64_t>(requestedCount);

		Decision decision;
		decision.requested = requested;

		std::uint32_t current = used_.load(std::memory_order_relaxed);
		while (true)
		{
			const std::uint32_t hard = hardCapacity_.load(std::memory_order_relaxed);
			const std::uint32_t ceiling = effectiveCapacity();
			const std::uint32_t hardRoom = current < hard ? hard - current : 0;
			const std::uint32_t profileRoom = current < ceiling ? ceiling - current : 0;
			const std::uint32_t room = std::min(hardRoom, profileRoom);
			const std::uint32_t grant = static_cast<std::uint32_t>(std::min(requested, static_cast<std::uint64_t>(room)));
			const std::uint32_t nextUsed = current + grant;

			if (used_.compare_exchange_weak(current, nextUsed, std::memory_order_acq_rel, std::memory_order_relaxed))
			{
				acceptedParticles_.fetch_add(grant, std::memory_order_relaxed);

				const std::uint64_t rejected = requested - grant;
				decision.accepted = grant;
				decision.rejected = rejected;

				if (rejected == 0)
				{
					decision.reason = Reason::None;
				}
				else
				{
					Reason reason;
					if (ceiling < hard && current >= ceiling)
						reason = Reason::ProfileLimit;
					else if (current >= hard)
						reason = Reason::Capacity;
					else
						reason = hardRoom <= profileRoom ? Reason::Capacity : Reason::ProfileLimit;
					decision.reason = reason;
					rejectedParticles_.fetch_add(rejected, std::memory_order_relaxed);

					if (reason == Reason::Capacity)
						capacityRejectedParticles_.fetch_add(rejected, std::memory_order_relaxed);
					else
						profileRejectedParticles_.fetch_add(rejected, std::memory_order_relaxed);

					lastReason_.store(static_cast<std::uint8_t>(reason), std::memory_order_relaxed);
					lastRejectedCount_.store(rejected, std::memory_order_relaxed);
				}

				return decision;
			}
		}
	}

	FramePlan planFrame(const FrameRequest &request)
	{
		FramePlan plan;
		plan.requested = 0;

		double deltaTime = request.deltaTime;
		if (!std::isfinite(deltaTime) || deltaTime < 0.0)
		{
			invalidTimeSteps_.fetch_add(1, std::memory_order_relaxed);
			plan.reason = Reason::InvalidTimeStep;
			lastReason_.store(static_cast<std::uint8_t>(Reason::InvalidTimeStep), std::memory_order_relaxed);
			return plan;
		}

		if (deltaTime > kMaximumDeltaTime)
		{
			deltaTime = kMaximumDeltaTime;
			deltaTimeClampedRequests_.fetch_add(1, std::memory_order_relaxed);
		}

		double rate = request.emissionRate;
		if (std::isnan(rate) || rate < 0.0)
		{
			invalidRates_.fetch_add(1, std::memory_order_relaxed);
			plan.reason = Reason::InvalidRate;
			lastReason_.store(static_cast<std::uint8_t>(Reason::InvalidRate), std::memory_order_relaxed);
			return plan;
		}

		if (!std::isfinite(rate) || rate > kMaximumEmissionRate)
		{
			rate = kMaximumEmissionRate;
			rateClampedRequests_.fetch_add(1, std::memory_order_relaxed);
		}

		std::uint64_t due = 0;
		double carry = 0.0;
		{
			advanceEnvelopeLocked(deltaTime);

			double carryBefore = carrySeconds_.load(std::memory_order_relaxed);
			while (true)
			{
				const double totalTime = carryBefore + deltaTime;
				double nextCarry = 0.0;
				std::uint64_t nextDue = 0;

				if (rate > 0.0)
				{
					const double scaled = totalTime * rate;
					if (scaled < static_cast<double>(std::numeric_limits<std::uint64_t>::max()))
						nextDue = static_cast<std::uint64_t>(std::floor(scaled + 1e-9));
					else
						nextDue = std::numeric_limits<std::uint64_t>::max();

					nextCarry = totalTime - static_cast<double>(nextDue) / rate;
					const double interval = 1.0 / rate;

					if (!std::isfinite(nextCarry) || nextCarry < 0.0)
						nextCarry = 0.0;
					if (nextCarry >= interval)
					{
						++nextDue;
						nextCarry -= interval;
					}
					if (nextCarry >= interval || nextCarry < 0.0)
						nextCarry = std::fmod(nextCarry, interval);
					if (nextCarry < 0.0 || !std::isfinite(nextCarry))
						nextCarry = 0.0;
					if (nextCarry >= interval)
						nextCarry = std::max(0.0, std::nextafter(interval, 0.0));
				}

				if (carrySeconds_.compare_exchange_weak(carryBefore, nextCarry, std::memory_order_acq_rel, std::memory_order_relaxed))
				{
					due = nextDue;
					carry = nextCarry;
					break;
				}
			}
		}

		plan.due = due;
		plan.carrySeconds = carry;

		const std::int64_t demand = static_cast<std::int64_t>(
			std::min<std::uint64_t>(due, static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())));
		const Decision decision = admit(demand, request.lifetime.min, request.lifetime.max);
		static_cast<Decision &>(plan) = decision;
		plan.due = due;
		plan.carrySeconds = carry;

		return plan;
	}

	void tick(double deltaTime)
	{
		if (!std::isfinite(deltaTime) || deltaTime < 0.0)
		{
			invalidTimeSteps_.fetch_add(1, std::memory_order_relaxed);
			return;
		}
		advanceEnvelopeLocked(std::min(deltaTime, kMaximumDeltaTime));
	}

	void release(std::uint32_t count = 1)
	{
		if (count == 0)
			return;

		releasedParticles_.fetch_add(count, std::memory_order_relaxed);
		std::uint32_t current = used_.load(std::memory_order_relaxed);
		while (true)
		{
			const std::uint32_t next = count >= current ? 0 : current - count;
			if (used_.compare_exchange_weak(current, next, std::memory_order_acq_rel, std::memory_order_relaxed))
				return;
		}
	}

	void setOccupancy(std::uint32_t count)
	{
		const std::uint32_t hard = hardCapacity_.load(std::memory_order_relaxed);
		used_.store(std::min(count, hard), std::memory_order_release);
	}

	void resetOccupancy()
	{
		used_.store(0, std::memory_order_release);
		carrySeconds_.store(0.0, std::memory_order_release);
	}

	void resetStats()
	{
		requests_.store(0, std::memory_order_relaxed);
		acceptedParticles_.store(0, std::memory_order_relaxed);
		rejectedParticles_.store(0, std::memory_order_relaxed);
		releasedParticles_.store(0, std::memory_order_relaxed);
		invalidRequests_.store(0, std::memory_order_relaxed);
		invalidLifetimeRequests_.store(0, std::memory_order_relaxed);
		capacityRejectedParticles_.store(0, std::memory_order_relaxed);
		profileRejectedParticles_.store(0, std::memory_order_relaxed);
		invalidTimeSteps_.store(0, std::memory_order_relaxed);
		invalidRates_.store(0, std::memory_order_relaxed);
		rateClampedRequests_.store(0, std::memory_order_relaxed);
		deltaTimeClampedRequests_.store(0, std::memory_order_relaxed);
		configClampedRequests_.store(0, std::memory_order_relaxed);
		lastReason_.store(static_cast<std::uint8_t>(Reason::None), std::memory_order_relaxed);
		lastRejectedCount_.store(0, std::memory_order_relaxed);
	}

	std::uint32_t occupancy() const
	{
		return used_.load(std::memory_order_acquire);
	}

	std::uint32_t hardCapacity() const
	{
		return hardCapacity_.load(std::memory_order_acquire);
	}

	std::uint32_t targetCapacity() const
	{
		return targetCapacity_.load(std::memory_order_acquire);
	}

	std::uint32_t effectiveCapacity() const
	{
		const std::uint64_t fixedPoint = smoothCapacityQ16_.load(std::memory_order_acquire);
		const std::uint64_t ceiling = (fixedPoint + kFixedPointScale - 1) / kFixedPointScale;
		const std::uint32_t hard = hardCapacity_.load(std::memory_order_acquire);
		return static_cast<std::uint32_t>(std::min<std::uint64_t>(ceiling, hard));
	}

	Stats snapshot() const
	{
		Stats stats;
		stats.requests = requests_.load(std::memory_order_relaxed);
		stats.acceptedParticles = acceptedParticles_.load(std::memory_order_relaxed);
		stats.rejectedParticles = rejectedParticles_.load(std::memory_order_relaxed);
		stats.releasedParticles = releasedParticles_.load(std::memory_order_relaxed);
		stats.invalidRequests = invalidRequests_.load(std::memory_order_relaxed);
		stats.invalidLifetimeRequests = invalidLifetimeRequests_.load(std::memory_order_relaxed);
		stats.capacityRejectedParticles = capacityRejectedParticles_.load(std::memory_order_relaxed);
		stats.profileRejectedParticles = profileRejectedParticles_.load(std::memory_order_relaxed);
		stats.invalidTimeSteps = invalidTimeSteps_.load(std::memory_order_relaxed);
		stats.invalidRates = invalidRates_.load(std::memory_order_relaxed);
		stats.rateClampedRequests = rateClampedRequests_.load(std::memory_order_relaxed);
		stats.deltaTimeClampedRequests = deltaTimeClampedRequests_.load(std::memory_order_relaxed);
		stats.configClampedRequests = configClampedRequests_.load(std::memory_order_relaxed);
		stats.used = occupancy();
		stats.hardCapacity = hardCapacity();
		stats.targetCapacity = targetCapacity();
		stats.effectiveCapacity = effectiveCapacity();
		stats.profile = static_cast<Profile>(profile_.load(std::memory_order_relaxed));
		stats.lastReason = static_cast<Reason>(lastReason_.load(std::memory_order_relaxed));
		stats.lastRejectedCount = lastRejectedCount_.load(std::memory_order_relaxed);
		return stats;
	}

	static const char *toString(Reason reason)
	{
		switch (reason)
		{
		case Reason::None: return "none";
		case Reason::InvalidCount: return "invalid_count";
		case Reason::InvalidTimeStep: return "invalid_time_step";
		case Reason::InvalidRate: return "invalid_rate";
		case Reason::InvalidLifetime: return "invalid_lifetime";
		case Reason::Capacity: return "hard_capacity";
		case Reason::ProfileLimit: return "quality_profile_limit";
		case Reason::NotConfigured: return "not_configured";
		case Reason::Overflow: return "overflow";
		}
		return "unknown";
	}

private:
	static constexpr std::uint64_t kFixedPointScale = 1u << 16;

	Decision rejectInvalid(Reason reason, std::uint64_t rejected)
	{
		invalidRequests_.fetch_add(1, std::memory_order_relaxed);
		if (reason == Reason::InvalidLifetime)
			invalidLifetimeRequests_.fetch_add(1, std::memory_order_relaxed);

		lastReason_.store(static_cast<std::uint8_t>(reason), std::memory_order_relaxed);
		lastRejectedCount_.store(rejected, std::memory_order_relaxed);

		Decision decision;
		decision.reason = reason;
		decision.rejected = rejected;
		return decision;
	}

	void advanceEnvelopeLocked(double deltaTime)
	{
		const std::uint64_t currentQ = smoothCapacityQ16_.load(std::memory_order_relaxed);
		const std::uint64_t targetQ = static_cast<std::uint64_t>(targetCapacity_.load(std::memory_order_relaxed)) * kFixedPointScale;
		const float response = smoothingRate_.load(std::memory_order_relaxed);
		const double factor = response <= 0.0f ? 1.0 : std::clamp(static_cast<double>(response) * deltaTime, 0.0, 1.0);

		double nextQ = static_cast<double>(currentQ) + (static_cast<double>(targetQ) - static_cast<double>(currentQ)) * factor;
		if (factor >= 1.0 || std::abs(nextQ - static_cast<double>(targetQ)) < static_cast<double>(kFixedPointScale) * 0.5)
			nextQ = static_cast<double>(targetQ);

		nextQ = std::clamp(nextQ, 0.0, static_cast<double>(std::numeric_limits<std::uint64_t>::max()));
		smoothCapacityQ16_.store(static_cast<std::uint64_t>(nextQ), std::memory_order_relaxed);
	}

	std::atomic<std::uint64_t> requests_{0};
	std::atomic<std::uint64_t> acceptedParticles_{0};
	std::atomic<std::uint64_t> rejectedParticles_{0};
	std::atomic<std::uint64_t> releasedParticles_{0};
	std::atomic<std::uint64_t> invalidRequests_{0};
	std::atomic<std::uint64_t> invalidLifetimeRequests_{0};
	std::atomic<std::uint64_t> capacityRejectedParticles_{0};
	std::atomic<std::uint64_t> profileRejectedParticles_{0};
	std::atomic<std::uint64_t> invalidTimeSteps_{0};
	std::atomic<std::uint64_t> invalidRates_{0};
	std::atomic<std::uint64_t> rateClampedRequests_{0};
	std::atomic<std::uint64_t> deltaTimeClampedRequests_{0};
	std::atomic<std::uint64_t> configClampedRequests_{0};

	std::atomic<std::uint32_t> hardCapacity_{kDefaultHardCapacity};
	std::atomic<std::uint32_t> targetCapacity_{kDefaultHardCapacity};
	std::atomic<std::uint64_t> smoothCapacityQ16_{0};
	std::atomic<std::uint32_t> used_{0};
	std::atomic<std::uint8_t> profile_{static_cast<std::uint8_t>(Profile::High)};
	std::atomic<float> smoothingRate_{6.0f};
	std::atomic<float> lowCapacityScale_{0.5f};
	std::atomic<std::uint8_t> lastReason_{static_cast<std::uint8_t>(Reason::None)};
	std::atomic<std::uint64_t> lastRejectedCount_{0};

	std::atomic<double> carrySeconds_{0.0};
};

} // namespace graphics
} // namespace love

#endif
