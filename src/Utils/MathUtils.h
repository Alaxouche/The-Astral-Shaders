#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <concepts>
#include <cstdint>
#include <type_traits>

namespace Util
{
	/** @brief Mixes a 32-bit value into a running 64-bit hash. */
	inline std::uint64_t HashCombine(std::uint64_t h, std::uint32_t v) noexcept
	{
		return h ^ (static_cast<std::uint64_t>(v) + 0x9e3779b9ull + (h << 6) + (h >> 2));
	}

	/** @brief Mixes a float into a running 64-bit hash via its bit pattern. */
	inline std::uint64_t HashCombineFloat(std::uint64_t h, float f) noexcept
	{
		return HashCombine(h, std::bit_cast<std::uint32_t>(f));
	}

	/** @brief Rounds a value to the nearest multiple of step, collapsing sub-step jitter before hashing. */
	inline float QuantizeFloat(float f, float step) noexcept
	{
		return std::round(f / step) * step;
	}

	inline float ClampFinite(float value, float fallback, float min, float max) noexcept
	{
		return std::clamp(std::isfinite(value) ? value : fallback, min, max);
	}

	/**
	 * @brief Clamps a finite value to [min, max]; a non-finite float returns @p fallback unclamped, integers are always clamped.
	 * @details Open Shaders argument order (value, min, max, fallback), kept apart from ClampFinite's
	 *          (value, fallback, min, max) so ported calls cannot swap the bounds silently.
	 */
	template <class T>
	[[nodiscard]] constexpr T ClampFiniteRange(T value, std::type_identity_t<T> min, std::type_identity_t<T> max, std::type_identity_t<T> fallback) noexcept
	{
		if constexpr (std::is_floating_point_v<T>)
			return std::isfinite(value) ? std::clamp(value, min, max) : fallback;
		else
			return std::clamp(value, min, max);
	}

	/** @brief Inclusive bounds of a numeric setting, shared by its slider and its clamp. */
	struct Range
	{
		float minimum;
		float maximum;
	};

	/**
	 * @brief Fraction of the way a value moves toward its target in one step of an exponential approach with time constant @p a_tau.
	 * @param a_deltaTime Step length in seconds.
	 * @param a_tau Time constant in seconds; zero or less jumps to the target (1).
	 */
	template <std::floating_point T>
	[[nodiscard]] inline T ExpBlend(T a_deltaTime, T a_tau) noexcept
	{
		return a_tau > T(0) ? T(1) - std::exp(-a_deltaTime / a_tau) : T(1);
	}

	/** @brief True when every component of the vector is finite. */
	[[nodiscard]] inline bool IsFinite(const DirectX::SimpleMath::Vector3& a_value) noexcept
	{
		return std::isfinite(a_value.x) && std::isfinite(a_value.y) && std::isfinite(a_value.z);
	}

	/** @brief Unit vector along a_value, or zero when it is too short or not finite. */
	[[nodiscard]] inline DirectX::SimpleMath::Vector3 SafeNormalize(const DirectX::SimpleMath::Vector3& a_value, float a_minimumLength = 1e-4f) noexcept
	{
		const float length = a_value.Length();
		return std::isfinite(length) && length > a_minimumLength ? a_value / length : DirectX::SimpleMath::Vector3{};
	}

	/** @brief Hermite step from edge0 to edge1, matching HLSL smoothstep. */
	inline float Smoothstep(float edge0, float edge1, float x) noexcept
	{
		const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
		return t * t * (3.0f - 2.0f * t);
	}

	/** @brief Moves current toward target at riseRate or fallRate per unit of step, without overshooting. */
	inline float Approach(float current, float target, float riseRate, float fallRate, float step) noexcept
	{
		return target > current ? std::min(target, current + riseRate * step) : std::max(target, current - fallRate * step);
	}
}
