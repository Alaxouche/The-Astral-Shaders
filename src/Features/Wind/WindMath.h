#pragma once

#include "Utils/MathUtils.h"

#include <algorithm>
#include <cmath>
#include <string_view>

/** @brief Small math and actor helpers shared by the Wind feature and its effect routers. */
namespace WindMath
{
	/** @brief Smallest range Smoothstep divides by, so equal edges give a step instead of NaN. */
	inline constexpr float kSmoothstepMinimumRange = 1e-4f;

	/** @brief Hermite smoothstep that tolerates equal edges, matching the shader's guarded version. */
	[[nodiscard]] inline float Smoothstep(float a_edge0, float a_edge1, float a_value) noexcept
	{
		const float range = std::max(a_edge1 - a_edge0, kSmoothstepMinimumRange);
		const float amount = std::clamp((a_value - a_edge0) / range, 0.0f, 1.0f);
		return amount * amount * (3.0f - 2.0f * amount);
	}

	/**
	 * @brief Fraction of the way a value moves toward its target in one step of an exponential approach.
	 * @param a_tau Time constant in seconds; zero or less jumps to the target (1).
	 */
	[[nodiscard]] inline float ExpBlend(float a_deltaTime, float a_tau) noexcept
	{
		return a_tau > 0.0f ? 1.0f - std::exp(-a_deltaTime / a_tau) : 1.0f;
	}

	/** @brief Case-insensitive ASCII substring test; an empty needle always matches. */
	[[nodiscard]] bool IContains(std::string_view a_text, std::string_view a_needle);

	/** @brief True when every component of the vector is finite. */
	[[nodiscard]] inline bool IsFinite(const float3& a_value) noexcept
	{
		return std::isfinite(a_value.x) && std::isfinite(a_value.y) && std::isfinite(a_value.z);
	}

	/** @brief Unit vector along @p a_value, or zero when it is not finite or no longer than @p a_minimumLength. */
	[[nodiscard]] inline float3 SafeNormalize(const float3& a_value, float a_minimumLength = 1e-4f) noexcept
	{
		const float length = a_value.Length();
		return std::isfinite(length) && length > a_minimumLength ? a_value / length : float3{};
	}

	/** @brief Horizontal unit direction of a velocity, or +X when it has no usable horizontal part. */
	[[nodiscard]] inline float3 GetHorizontalVelocityDirection(const RE::NiPoint3& a_velocity) noexcept
	{
		const float length = std::sqrt(a_velocity.x * a_velocity.x + a_velocity.y * a_velocity.y);
		if (!std::isfinite(length) || length <= 1e-4f)
			return { 1.0f, 0.0f, 0.0f };
		return { a_velocity.x / length, a_velocity.y / length, 0.0f };
	}

	/**
	 * @brief True for dragon actors: the ActorTypeDragon keyword, or the dragon behavior graph for races without it.
	 * @note Reads only race records, safe from any thread.
	 */
	[[nodiscard]] bool IsDragon(const RE::Actor& a_actor, const RE::BGSKeyword* a_dragonKeyword = nullptr);

	/**
	 * @brief World position of the actor's 3D root, or its bound centre while unloaded.
	 * @note Reads actor 3D: call on the main thread.
	 */
	[[nodiscard]] float3 GetVisualOrigin(RE::Actor& a_actor) noexcept;

	/**
	 * @brief World position of the actor's voice/other magic node, or a point near head height without one.
	 * @note Reads actor 3D: call on the main thread.
	 */
	[[nodiscard]] float3 GetMagicOrigin(RE::Actor& a_actor) noexcept;

	/** @brief Unit direction the actor aims along, from its aim angles or its rotation. */
	[[nodiscard]] float3 GetAimDirection(RE::Actor& a_actor) noexcept;
}
