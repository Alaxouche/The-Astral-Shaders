#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_map>

// Pure decision logic for skipping redundant per-frame light attach walks, kept free of engine types.
namespace LightAttachGate
{
	/** @brief The light's state that must match exactly for a walk to be skipped: pointers, flags, portal graphs. */
	using Signature = std::array<std::uint32_t, 12>;

	/**
	 * @brief The light's geometric state, compared with a tolerance.
	 *
	 * The walk tests each scene node's bounding sphere against the light's sphere, so a small move or radius change only
	 * alters the result for nodes at the edge of the light's reach, where its attenuation is already near zero. Flickering
	 * torches jitter both every frame; comparing them exactly made every flickering light walk every frame.
	 */
	struct Placement
	{
		float position[3]{};  // the NiLight's world position, which the walk tests
		float radius = 0.0f;
	};

	/** @brief Remembers each light's state at its last attach walk and decides when the next walk can be skipped. */
	class Tracker
	{
	public:
		/** @brief Lights tracked at once; reaching it empties the table, which only costs every light one extra walk. */
		static constexpr std::size_t kMaxTrackedLights = 8192;

		/** @brief Largest move, as a fraction of the light's radius, that still skips the walk; bounded by kMaxMoveUnits. */
		static constexpr float kMoveFraction = 0.02f;
		static constexpr float kMaxMoveUnits = 16.0f;
		/** @brief Largest relative radius change that still skips the walk. */
		static constexpr float kRadiusFraction = 0.02f;

		/** @brief True when a_now is within tolerance of a_walked, the placement at the light's last walk. */
		static bool Close(const Placement& a_walked, const Placement& a_now)
		{
			const float reach = a_walked.radius > 0.0f ? a_walked.radius : 0.0f;
			const float move = reach * kMoveFraction < kMaxMoveUnits ? reach * kMoveFraction : kMaxMoveUnits;
			float distanceSq = 0.0f;
			for (int i = 0; i < 3; ++i) {
				const float d = a_now.position[i] - a_walked.position[i];
				distanceSq += d * d;
			}
			// NaN fails every comparison and walks
			if (!(distanceSq <= move * move))
				return false;
			const float radiusChange = a_now.radius - a_walked.radius;
			return radiusChange * radiusChange <= (reach * kRadiusFraction) * (reach * kRadiusFraction);
		}

		/**
		 * @brief True when a_light needs an attach walk on a_frame: it is new, its signature changed, it moved or resized past
		 * the tolerance since its last walk, or its staggered refresh is due.
		 * @param a_refreshFrames Longest run of frames an unchanged light is skipped; 0 never skips.
		 */
		bool ShouldWalk(const void* a_light, const Signature& a_signature, const Placement& a_placement, std::uint64_t a_frame, std::uint32_t a_refreshFrames)
		{
			if (a_refreshFrames == 0)
				return true;
			if (entries.size() >= kMaxTrackedLights)
				entries.clear();
			const auto [it, inserted] = entries.try_emplace(a_light);
			Entry& entry = it->second;
			if (inserted) {
				entry.phase = nextPhase++;
				return true;
			}
			if (entry.signature != a_signature || !Close(entry.placement, a_placement))
				return true;
			return (a_frame + entry.phase) % a_refreshFrames == 0;
		}

		/** @brief Stores a_light's state after a walk, so the next frame compares against what the walk left behind. */
		void RecordWalk(const void* a_light, const Signature& a_signature, const Placement& a_placement)
		{
			auto& entry = entries[a_light];
			entry.signature = a_signature;
			entry.placement = a_placement;
		}

		/** @brief Drops a_light, so its next visit is walked. For a light the gate stops handling, such as one that becomes a shadow light. */
		void Forget(const void* a_light) { entries.erase(a_light); }

		void Clear() noexcept { entries.clear(); }
		[[nodiscard]] std::size_t Size() const noexcept { return entries.size(); }

	private:
		struct Entry
		{
			Signature signature{};
			Placement placement{};
			std::uint32_t phase = 0;
		};

		std::unordered_map<const void*, Entry> entries;
		std::uint32_t nextPhase = 0;
	};
}
