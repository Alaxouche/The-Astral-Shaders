#pragma once

#include <Tracy/Tracy.hpp>
#include <Tracy/TracyD3D11.hpp>

#include <functional>
#include <optional>
#include <string_view>

#include "Utils/Macros.h"

namespace GpuPassCapabilities
{
	/** @brief Registers the feature prefix owned by a named GPU pass. */
	bool Register(std::string_view passName);

	/** @brief Checks whether an executed GPU pass declared this feature prefix. */
	bool Contains(std::string_view featurePrefix);
}

/// Tracy CPU zones must nest strictly LIFO per thread. `Scoped` (default) is a
/// plain stack local, so that's automatic. `Spanning` is for a pass held in a
/// class member with a lifetime crossing multiple calls (e.g. State::grassGpuPass):
/// it skips only the Tracy CPU zone, which can't validate a lifetime like that,
/// and keeps the internal profiler pass, Tracy GPU zone, and PIX annotation.
enum class GpuPassSpan
{
	Scoped,
	Spanning,
};

/// RAII scope that fans a single pass name to all three instrumentation sinks:
///   1. Internal profiler (GPU timestamp + CPU QPC → Profiling table)
///   2. Tracy CPU zone (always-on when TRACY_ENABLE; not gated on frameAnnotations)
///   3. Tracy GPU zone (always-on when TRACY_ENABLE and a D3D11 context exists)
///   4. RenderDoc/PIX ID3DUserDefinedAnnotation (when frameAnnotations is true)
///
/// Use via the convenience macros at render-pass entry points:
///   CS_GPU_PASS("Feature::PassName");                     // literal name, zero allocation
///   CS_GPU_PASS_SELECT(cond, "A", "B");                   // literal ternary, zero allocation
///   CS_GPU_PASS_DYNAMIC(runtimeName);                     // runtime name, allocates
struct ScopedGpuPass
{
	/** @brief Opens a pass using Tracy's dynamic source-location path. name is copied, not retained. */
	explicit ScopedGpuPass(std::string_view name, GpuPassSpan span = GpuPassSpan::Scoped);
#ifdef TRACY_ENABLE
	/** @brief Opens a pass using a caller-supplied static source location (zero allocation). name is copied, not retained. */
	ScopedGpuPass(const tracy::SourceLocationData* srcloc, std::string_view name, GpuPassSpan span = GpuPassSpan::Scoped);
#endif
	~ScopedGpuPass();

	ScopedGpuPass(const ScopedGpuPass&) = delete;
	ScopedGpuPass& operator=(const ScopedGpuPass&) = delete;
	ScopedGpuPass(ScopedGpuPass&&) = delete;
	ScopedGpuPass& operator=(ScopedGpuPass&&) = delete;

private:
#ifdef TRACY_ENABLE
	std::optional<tracy::ScopedZone> cpuZone;
	std::optional<tracy::D3D11ZoneScope> gpuZone;
#endif
	bool annotationOpen = false;
	bool profilerActive = false;
};

// tracy::SourceLocationData only exists when TRACY_ENABLE is defined (same rule
// Tracy's own ZoneNamedN follows) -- fall back to the dynamic-name constructor
// when disabled, since no allocation-avoidance is needed with Tracy compiled out.
#ifdef TRACY_ENABLE
#	define CS_GPU_PASS(name)                                                                                                                              \
		[[maybe_unused]] static const bool CS_DETAIL_CONCAT(cs_gpu_pass_capability_, __LINE__) = GpuPassCapabilities::Register(name);                      \
		static constexpr tracy::SourceLocationData CS_DETAIL_CONCAT(cs_gpu_pass_srcloc_, __LINE__){ name, __FUNCTION__, __FILE__, (uint32_t)__LINE__, 0 }; \
		ScopedGpuPass CS_DETAIL_CONCAT(cs_gpu_pass_, __LINE__) { &CS_DETAIL_CONCAT(cs_gpu_pass_srcloc_, __LINE__), name }

/// Two static srclocs, not one: a shared static would latch onto whichever branch
/// evaluated first and never reflect the other one again.
#	define CS_GPU_PASS_SELECT(cond, name1, name2)                                                                                                           \
		[[maybe_unused]] static const bool CS_DETAIL_CONCAT(cs_gpu_pass_capability1_, __LINE__) = GpuPassCapabilities::Register(name1);                      \
		[[maybe_unused]] static const bool CS_DETAIL_CONCAT(cs_gpu_pass_capability2_, __LINE__) = GpuPassCapabilities::Register(name2);                      \
		static constexpr tracy::SourceLocationData CS_DETAIL_CONCAT(cs_gpu_pass_srcloc1_, __LINE__){ name1, __FUNCTION__, __FILE__, (uint32_t)__LINE__, 0 }; \
		static constexpr tracy::SourceLocationData CS_DETAIL_CONCAT(cs_gpu_pass_srcloc2_, __LINE__){ name2, __FUNCTION__, __FILE__, (uint32_t)__LINE__, 0 }; \
		const bool CS_DETAIL_CONCAT(cs_gpu_pass_cond_, __LINE__) = (cond);                                                                                   \
		ScopedGpuPass CS_DETAIL_CONCAT(cs_gpu_pass_, __LINE__) { CS_DETAIL_CONCAT(cs_gpu_pass_cond_, __LINE__) ? &CS_DETAIL_CONCAT(cs_gpu_pass_srcloc1_, __LINE__) : &CS_DETAIL_CONCAT(cs_gpu_pass_srcloc2_, __LINE__), CS_DETAIL_CONCAT(cs_gpu_pass_cond_, __LINE__) ? std::string_view(name1) : std::string_view(name2) }
#else
#	define CS_GPU_PASS(name)                                                                    \
		[[maybe_unused]] static const bool CS_DETAIL_CONCAT(cs_gpu_pass_capability_, __LINE__) = \
			GpuPassCapabilities::Register(name);                                                 \
		ScopedGpuPass CS_DETAIL_CONCAT(cs_gpu_pass_, __LINE__) { name }

#	define CS_GPU_PASS_SELECT(cond, name1, name2)                                                                                      \
		[[maybe_unused]] static const bool CS_DETAIL_CONCAT(cs_gpu_pass_capability1_, __LINE__) = GpuPassCapabilities::Register(name1); \
		[[maybe_unused]] static const bool CS_DETAIL_CONCAT(cs_gpu_pass_capability2_, __LINE__) = GpuPassCapabilities::Register(name2); \
		const bool CS_DETAIL_CONCAT(cs_gpu_pass_cond_, __LINE__) = (cond);                                                              \
		ScopedGpuPass CS_DETAIL_CONCAT(cs_gpu_pass_, __LINE__) { CS_DETAIL_CONCAT(cs_gpu_pass_cond_, __LINE__) ? std::string_view(name1) : std::string_view(name2) }
#endif

#define CS_GPU_PASS_DYNAMIC(name)                                                     \
	const auto& CS_DETAIL_CONCAT(cs_gpu_pass_name_, __LINE__) = (name);               \
	[[maybe_unused]] const bool CS_DETAIL_CONCAT(cs_gpu_pass_capability_, __LINE__) = \
		GpuPassCapabilities::Register(CS_DETAIL_CONCAT(cs_gpu_pass_name_, __LINE__)); \
	ScopedGpuPass CS_DETAIL_CONCAT(cs_gpu_pass_, __LINE__) { CS_DETAIL_CONCAT(cs_gpu_pass_name_, __LINE__) }

/**
 * CPU cost counters for work a GPU timer cannot see: per-draw hooks and per-frame CPU updates.
 * A scope adds its render-thread time (minus profiler passes and counter scopes opened inside it)
 * to a named slot; the profiler turns each slot into a CPU-only row "<Feature>::CPU <what>" once per frame.
 * Scopes cost one atomic load while the profiler is inactive, two QueryPerformanceCounter calls while it is.
 */
namespace ProfilerCpu
{
	using CounterId = uint16_t;
	inline constexpr CounterId kInvalidCounter = 0xFFFF;
	inline constexpr uint32_t kMaxCounters = 128;

	/** @brief Registers a counter name once (thread-safe); returns kInvalidCounter when the table is full. */
	CounterId Register(std::string_view name);

	/** @brief Adds ticks measured inside the innermost open scope to that scope's children (so they are not counted twice). */
	void NoteChildTicks(int64_t ticks);

	/** @brief Calls a_visit(name, ticks) for every counter with ticks since the last drain, and zeroes them. */
	void Drain(const std::function<void(std::string_view, int64_t)>& a_visit);

	/** @brief True while the profiler records; scopes skip timing otherwise. */
	bool Enabled();

	inline constexpr uint32_t kMaxDrawKinds = 8;

	/**
	 * @brief Counts one draw of a_kind against the innermost open scope, or against "no scope" when none is open.
	 * Render thread only, like the scopes. Kinds at or above kMaxDrawKinds are ignored.
	 */
	void NoteDraw(uint32_t a_kind);

	/**
	 * @brief Calls a_visit(scope name, kind, draws) for every scope and kind with draws since the last call, and zeroes them.
	 * The name is empty for draws made outside every scope.
	 */
	void DrainDraws(const std::function<void(std::string_view, uint32_t, uint32_t)>& a_visit);

	struct Scope
	{
		explicit Scope(CounterId a_id);
		~Scope();
		Scope(const Scope&) = delete;
		Scope& operator=(const Scope&) = delete;

		CounterId id = kInvalidCounter;
		int64_t start = 0;
		int64_t children = 0;
		Scope* parent = nullptr;
	};
}

#define CS_CPU_COUNTER(name)                                                                                   \
	static const ProfilerCpu::CounterId CS_DETAIL_CONCAT(cs_cpu_counter_id_, __LINE__) = ProfilerCpu::Register(name); \
	ProfilerCpu::Scope CS_DETAIL_CONCAT(cs_cpu_counter_, __LINE__) { CS_DETAIL_CONCAT(cs_cpu_counter_id_, __LINE__) }
