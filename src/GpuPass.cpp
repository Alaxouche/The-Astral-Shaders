// Named GPU passes (Open Shaders' GpuPass), on this fork's profiler: each pass opens a profiler pass
// and, when Tracy is compiled in, a Tracy CPU and GPU zone. This fork has no PIX annotation layer.

#include "GpuPass.h"

#include "Globals.h"
#include "Profiler.h"
#include "State.h"

#include <array>
#include <atomic>
#include <mutex>
#include <set>
#include <string>

namespace
{
	struct GpuPassCapabilityRegistry
	{
		std::mutex mutex;
		std::set<std::string, std::less<>> featurePrefixes;
	};

	GpuPassCapabilityRegistry& GetGpuPassCapabilityRegistry()
	{
		static GpuPassCapabilityRegistry registry;
		return registry;
	}
}

bool GpuPassCapabilities::Register(std::string_view passName)
{
	const auto separator = passName.find("::");
	if (separator == std::string_view::npos || separator == 0)
		return false;

	// The registry is append-only, so successful registrations remain valid on every thread.
	thread_local std::set<std::string, std::less<>> registeredPrefixes;
	const auto prefix = passName.substr(0, separator);
	if (registeredPrefixes.contains(prefix))
		return true;

	auto& registry = GetGpuPassCapabilityRegistry();
	std::scoped_lock lock(registry.mutex);
	if (!registry.featurePrefixes.contains(prefix))
		registry.featurePrefixes.emplace(prefix);
	registeredPrefixes.emplace(prefix);
	return true;
}

bool GpuPassCapabilities::Contains(std::string_view featurePrefix)
{
	auto& registry = GetGpuPassCapabilityRegistry();
	std::scoped_lock lock(registry.mutex);
	return registry.featurePrefixes.contains(featurePrefix);
}

#ifdef TRACY_ENABLE
ScopedGpuPass::ScopedGpuPass(const tracy::SourceLocationData* srcloc, std::string_view name, GpuPassSpan span)
{
	if (auto* profiler = globals::profiler) {
		profiler->BeginPass(std::string(name));
		profilerActive = true;
	}
	if (span == GpuPassSpan::Scoped)
		cpuZone.emplace(srcloc, -1, true);
	if (auto* state = globals::state; state && state->tracyCtx)
		gpuZone.emplace(state->tracyCtx, srcloc, true);
}
#endif

ScopedGpuPass::ScopedGpuPass(std::string_view name, [[maybe_unused]] GpuPassSpan span)
{
	if (auto* profiler = globals::profiler) {
		profiler->BeginPass(std::string(name));
		profilerActive = true;
	}
#ifdef TRACY_ENABLE
	if (span == GpuPassSpan::Scoped) {
		cpuZone.emplace(
			uint32_t(0),
			"GpuPass", sizeof("GpuPass") - 1,
			"ScopedGpuPass", sizeof("ScopedGpuPass") - 1,
			name.data(), name.size(),
			uint32_t(0), -1, true);
	}
	if (auto* state = globals::state; state && state->tracyCtx) {
		gpuZone.emplace(state->tracyCtx,
			uint32_t(0),
			"GpuPass", sizeof("GpuPass") - 1,
			"ScopedGpuPass", sizeof("ScopedGpuPass") - 1,
			name.data(), name.size(),
			0, true);
	}
#endif
}

ScopedGpuPass::~ScopedGpuPass()
{
#ifdef TRACY_ENABLE
	gpuZone.reset();
	cpuZone.reset();
#endif
	if (profilerActive && globals::profiler)
		globals::profiler->EndPass();
}

namespace ProfilerCpu
{
	namespace
	{
		struct Slot
		{
			std::string name;
			std::atomic<int64_t> ticks{ 0 };
		};

		struct Registry
		{
			std::mutex mutex;
			std::array<Slot, kMaxCounters> slots;
			std::atomic<uint32_t> count{ 0 };
		};

		Registry& GetRegistry()
		{
			static Registry registry;
			return registry;
		}

		thread_local Scope* innermost = nullptr;

		int64_t Now()
		{
			LARGE_INTEGER now;
			QueryPerformanceCounter(&now);
			return now.QuadPart;
		}
	}

	CounterId Register(std::string_view name)
	{
		auto& registry = GetRegistry();
		std::scoped_lock lock(registry.mutex);
		const uint32_t count = registry.count.load(std::memory_order_relaxed);
		for (uint32_t i = 0; i < count; i++)
			if (registry.slots[i].name == name)
				return static_cast<CounterId>(i);
		if (count >= kMaxCounters)
			return kInvalidCounter;
		registry.slots[count].name.assign(name);
		registry.count.store(count + 1, std::memory_order_release);
		// Lets a feature with only CPU counters show its cost chip
		GpuPassCapabilities::Register(name);
		return static_cast<CounterId>(count);
	}

	bool Enabled()
	{
		auto* profiler = globals::profiler;
		return profiler && profiler->IsActive();
	}

	void NoteChildTicks(int64_t ticks)
	{
		if (innermost)
			innermost->children += ticks;
	}

	void Drain(const std::function<void(std::string_view, int64_t)>& a_visit)
	{
		auto& registry = GetRegistry();
		const uint32_t count = registry.count.load(std::memory_order_acquire);
		for (uint32_t i = 0; i < count; i++) {
			const int64_t ticks = registry.slots[i].ticks.exchange(0, std::memory_order_relaxed);
			if (ticks > 0)
				a_visit(registry.slots[i].name, ticks);
		}
	}

	Scope::Scope(CounterId a_id)
	{
		if (a_id == kInvalidCounter || !Enabled())
			return;
		id = a_id;
		parent = innermost;
		innermost = this;
		start = Now();
	}

	Scope::~Scope()
	{
		if (id == kInvalidCounter)
			return;
		const int64_t elapsed = Now() - start;
		innermost = parent;
		if (parent)
			parent->children += elapsed;
		const int64_t own = elapsed - children;
		if (own > 0)
			GetRegistry().slots[id].ticks.fetch_add(own, std::memory_order_relaxed);
	}
}
