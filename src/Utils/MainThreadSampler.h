#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

/**
 * Sampling profiler for the main thread, for the time the "Scene::" CPU counters cannot see: game logic,
 * scripts, physics, AI and other SKSE plugins.
 *
 * A background thread suspends the main thread about 250 times a second, copies its live stack, resumes it,
 * then walks the copy with the x64 unwind tables. Nothing that can take a lock (allocation, module lookup,
 * function table lookup) runs while the main thread is suspended. Each sample counts against:
 * - its phase: the function Main::Update called that is on the stack (engine function by Address Library ID,
 *   or the module of a plugin hook installed at that call),
 * - the module the sample landed in, and every module on its stack (once each),
 * - the innermost SkyrimSE.exe function, by Address Library ID, and every one on the stack,
 * - the innermost CommunityShaders.dll function, by RVA of its start followed by its name when the PDB sits next
 *   to the DLL (otherwise resolve offline: .astral/resolve_cs_rva.py), and every one on the stack,
 * - self time: the CommunityShaders.dll or SkyrimSE.exe function whose own code was running, counting calls
 *   into the C runtime (memcpy, operator new) as its own. "Innermost" rows include engine work below a hook;
 *   self rows do not,
 * - the feature owning that self time, from the source file of the CommunityShaders.dll function (needs the PDB).
 * Samples with the engine's render function (Main::Render) on the stack are tagged "render", the others "game".
 * Counts accumulate without decay over one window, so a long capture gives stable per-function figures. A window
 * opens when the profiler becomes active (performance overlay, Performance or Profiling page) or on Reset(), and
 * sampling runs only while the profiler is active.
 */
namespace MainThreadSampler
{
	/** @brief Registers the calling thread as the one to sample and starts the sampler thread, once. Call from the main thread. */
	void RegisterMainThread();

	struct Row
	{
		std::string name;
		double samples = 0.0;
	};

	struct Report
	{
		double total = 0.0;                ///< Sample count in the window, all samples.
		double seconds = 0.0;              ///< Window length.
		uint32_t frames = 0;               ///< Frames rendered during the window.
		double render = 0.0;               ///< Samples with Main::Render on the stack.
		std::vector<Row> phases;           ///< What Main::Update was running.
		std::vector<Row> leafModules;      ///< Module the sample landed in.
		std::vector<Row> stackModules;     ///< Every module on the stack, once per sample.
		std::vector<Row> engineFunctions;  ///< Innermost SkyrimSE.exe function.
		std::vector<Row> engineInclusive;  ///< Every SkyrimSE.exe function on the stack, once per sample.
		std::vector<Row> csFunctions;      ///< Innermost CommunityShaders.dll function, as "CS+0x<function RVA>".
		std::vector<Row> csInclusive;      ///< Every CommunityShaders.dll function on the stack, once per sample.
		std::vector<Row> csSelf;           ///< CommunityShaders.dll function whose own code ran (C runtime calls included).
		std::vector<Row> engineSelf;       ///< SkyrimSE.exe function whose own code ran (C runtime calls included).
		std::vector<Row> featureSelf;      ///< Feature short name ("Core" outside src/Features) owning the CS self time.
	};

	/** @brief Clears the counts and opens a new window. Thread-safe. */
	void Reset();

	/** @brief Copies the window's counts; each list is sorted by samples and cut to a_top rows. Thread-safe. */
	Report Snapshot(size_t a_top);

	/**
	 * @brief Main-thread milliseconds per frame spent in each feature's own code (hooks included), by feature short name.
	 * Averaged over the current window; empty while the sampler is idle or without the PDB. Thread-safe.
	 */
	std::unordered_map<std::string, double> FeatureSelfMs();
}
