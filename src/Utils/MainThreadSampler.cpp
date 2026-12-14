#include "MainThreadSampler.h"

#include "Feature.h"
#include "Globals.h"
#include "Profiler.h"
#include "State.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>
#include <unordered_map>

#include <psapi.h>

#include <DbgHelp.h>
#pragma comment(lib, "dbghelp.lib")

namespace MainThreadSampler
{
	namespace
	{
		constexpr LONGLONG kIntervalHundredNs = 40000;  // 4 ms
		constexpr size_t kMaxFrames = 128;
		constexpr size_t kStackCopyBytes = 256 * 1024;
		constexpr BYTE kUnwindFlagChainInfo = 0x4;
		constexpr DWORD kHighResolutionTimer = 0x00000002;   // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
		constexpr uintptr_t kMaxStackBytes = 64 * 1024 * 1024;  // sanity bound below the stack base

		struct ModuleRange
		{
			uintptr_t base = 0;
			uintptr_t end = 0;
			std::string name;
		};

		using Counts = std::unordered_map<std::string, double>;

		std::once_flag started;
		DWORD mainThreadId = 0;
		uintptr_t stackHigh = 0;

		std::mutex lock;
		double total = 0.0;
		double render = 0.0;
		Counts phases;
		Counts leafModules;
		Counts stackModules;
		Counts engineFunctions;
		Counts engineInclusive;
		Counts csFunctions;
		Counts csInclusive;
		Counts csSelf;
		Counts engineSelf;
		Counts featureSelf;

		/** @brief C runtime modules: time in them belongs to the function that called them. */
		bool IsRuntimeModule(const std::string& a_name)
		{
			static constexpr std::array<std::string_view, 5> kRuntime = { "VCRUNTIME140.dll", "VCRUNTIME140_1.dll", "ucrtbase.dll", "MSVCP140.dll", "msvcrt.dll" };
			return std::ranges::any_of(kRuntime, [&](std::string_view a_runtime) { return _stricmp(a_name.c_str(), a_runtime.data()) == 0; });
		}

		std::vector<ModuleRange> EnumerateModules()
		{
			std::vector<ModuleRange> modules;
			const HANDLE process = GetCurrentProcess();
			std::vector<HMODULE> handles(1024);
			DWORD needed = 0;
			if (!K32EnumProcessModules(process, handles.data(), static_cast<DWORD>(handles.size() * sizeof(HMODULE)), &needed))
				return modules;
			handles.resize(std::min<size_t>(handles.size(), needed / sizeof(HMODULE)));
			for (const auto handle : handles) {
				MODULEINFO info{};
				if (!K32GetModuleInformation(process, handle, &info, sizeof(info)))
					continue;
				char name[MAX_PATH]{};
				if (!K32GetModuleBaseNameA(process, handle, name, MAX_PATH))
					continue;
				const auto base = reinterpret_cast<uintptr_t>(info.lpBaseOfDll);
				modules.push_back({ base, base + info.SizeOfImage, name });
			}
			std::ranges::sort(modules, {}, &ModuleRange::base);
			return modules;
		}

		const ModuleRange* FindModule(const std::vector<ModuleRange>& a_modules, uintptr_t a_address)
		{
			auto it = std::ranges::upper_bound(a_modules, a_address, {}, &ModuleRange::base);
			if (it == a_modules.begin())
				return nullptr;
			--it;
			return a_address < it->end ? &*it : nullptr;
		}

		/** @brief Copies the main thread's live stack; SEH-guarded, no C++ objects. */
		size_t CopyStack(uintptr_t a_rsp, uint8_t* a_out)
		{
			const size_t bytes = std::min<size_t>(stackHigh - a_rsp, kStackCopyBytes);
			__try {
				std::memcpy(a_out, reinterpret_cast<const void*>(a_rsp), bytes);
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return 0;
			}
			return bytes;
		}

		void MapIntoCopy(DWORD64& a_register, uintptr_t a_rsp, uintptr_t a_copy, size_t a_bytes)
		{
			if (a_register >= a_rsp && a_register < a_rsp + a_bytes)
				a_register = a_copy + (a_register - a_rsp);
		}

		/**
		 * @brief Walks the stack copy with the unwind tables. Registers that point into the original stack are
		 * redirected into the copy, so reads see the stack as it was when the thread was suspended.
		 * SEH-guarded: a bad frame ends the walk.
		 */
		size_t Walk(CONTEXT a_context, uintptr_t a_rsp, const uint8_t* a_copy, size_t a_bytes, uintptr_t* a_frames)
		{
			const auto copy = reinterpret_cast<uintptr_t>(a_copy);
			const auto remap = [&](CONTEXT& c) {
				MapIntoCopy(c.Rsp, a_rsp, copy, a_bytes);
				MapIntoCopy(c.Rbp, a_rsp, copy, a_bytes);
				MapIntoCopy(c.Rbx, a_rsp, copy, a_bytes);
				MapIntoCopy(c.Rsi, a_rsp, copy, a_bytes);
				MapIntoCopy(c.Rdi, a_rsp, copy, a_bytes);
				MapIntoCopy(c.R12, a_rsp, copy, a_bytes);
				MapIntoCopy(c.R13, a_rsp, copy, a_bytes);
				MapIntoCopy(c.R14, a_rsp, copy, a_bytes);
				MapIntoCopy(c.R15, a_rsp, copy, a_bytes);
			};
			size_t count = 0;
			__try {
				remap(a_context);
				while (count < kMaxFrames) {
					a_frames[count++] = a_context.Rip;
					DWORD64 imageBase = 0;
					if (auto* entry = RtlLookupFunctionEntry(a_context.Rip, &imageBase, nullptr)) {
						PVOID handlerData = nullptr;
						DWORD64 establisherFrame = 0;
						RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, a_context.Rip, entry, &a_context, &handlerData, &establisherFrame, nullptr);
					} else {
						// leaf code without unwind data (trampolines): the return address is on top
						a_context.Rip = *reinterpret_cast<const DWORD64*>(a_context.Rsp);
						a_context.Rsp += 8;
					}
					if (a_context.Rip == 0)
						break;
					remap(a_context);
					if (a_context.Rsp < copy || a_context.Rsp >= copy + a_bytes)
						break;
				}
			} __except (EXCEPTION_EXECUTE_HANDLER) {
			}
			return count;
		}

		/** @brief Start of the function holding a_address, following chained unwind entries to the primary one; 0 without unwind data. */
		uintptr_t FunctionStart(uintptr_t a_address)
		{
			DWORD64 imageBase = 0;
			const auto* entry = RtlLookupFunctionEntry(a_address, &imageBase, nullptr);
			for (int depth = 0; entry && depth < 8; ++depth) {
				const auto* info = reinterpret_cast<const BYTE*>(imageBase + entry->UnwindData);
				if (((info[0] >> 3) & kUnwindFlagChainInfo) == 0)
					return static_cast<uintptr_t>(imageBase + entry->BeginAddress);
				const BYTE codes = info[2];
				entry = reinterpret_cast<const RUNTIME_FUNCTION*>(info + 4 + ((codes + 1) & ~1) * 2);
			}
			return 0;
		}

		/** @brief Address Library ID at or below an executable offset. */
		uint64_t NearestId(const REL::Offset2ID& a_offsets, uintptr_t a_offset)
		{
			auto it = std::upper_bound(a_offsets.begin(), a_offsets.end(), a_offset, [](uintptr_t a_value, const auto& a_mapping) { return a_value < a_mapping.offset; });
			if (it == a_offsets.begin())
				return 0;
			return std::prev(it)->id;
		}

		/**
		 * In-game names for CommunityShaders.dll functions, read from the PDB next to the DLL with DbgHelp.
		 * DbgHelp is single threaded: only the sampler thread calls it, under its own handle, and the PDB is
		 * released after a minute without sampling. Each function also gets the feature that owns it, from the
		 * source file it is defined in (src/Features/<Feature>...); code outside src/Features counts as "Core".
		 */
		struct Symbol
		{
			std::string name;     ///< Undecorated name, or empty without a PDB.
			std::string feature;  ///< Owning feature's short name, "Core", or empty without a PDB.
		};
		std::unordered_map<uintptr_t, Symbol> symbols;  // by function RVA; sampler thread only
		int symbolsDummy = 0;
		const HANDLE symbolHandle = reinterpret_cast<HANDLE>(&symbolsDummy);  // unique, not the process handle
		bool symbolsReady = false;
		bool symbolsFailed = false;
		std::chrono::steady_clock::time_point lastSymbolUse;
		constexpr auto kSymbolIdleRelease = std::chrono::seconds(60);

		bool LoadSymbols(uintptr_t a_selfBase)
		{
			if (symbolsReady)
				return true;
			if (symbolsFailed)
				return false;
			symbolsFailed = true;  // until proven otherwise
			wchar_t path[MAX_PATH]{};
			if (!GetModuleFileNameW(reinterpret_cast<HMODULE>(a_selfBase), path, MAX_PATH))
				return false;
			MODULEINFO info{};
			if (!K32GetModuleInformation(GetCurrentProcess(), reinterpret_cast<HMODULE>(a_selfBase), &info, sizeof(info)))
				return false;
			const auto directory = std::filesystem::path(path).parent_path();
			SymSetOptions(SymGetOptions() | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES | SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS);
			if (!SymInitializeW(symbolHandle, directory.c_str(), FALSE)) {
				logger::info("[MainThreadSampler] DbgHelp unavailable ({}); functions stay as RVAs", GetLastError());
				return false;
			}
			if (!SymLoadModuleExW(symbolHandle, nullptr, path, nullptr, a_selfBase, info.SizeOfImage, nullptr, 0)) {
				logger::info("[MainThreadSampler] cannot load CommunityShaders.dll symbols ({}); functions stay as RVAs", GetLastError());
				SymCleanup(symbolHandle);
				return false;
			}
			IMAGEHLP_MODULEW64 module{};
			module.SizeOfStruct = sizeof(module);
			SymGetModuleInfoW64(symbolHandle, a_selfBase, &module);
			symbolsFailed = false;
			symbolsReady = true;
			lastSymbolUse = std::chrono::steady_clock::now();
			logger::info("[MainThreadSampler] symbols loaded from {}", std::filesystem::path(module.LoadedPdbName).filename().string());
			return true;
		}

		void ReleaseSymbols()
		{
			if (!symbolsReady)
				return;
			SymCleanup(symbolHandle);
			symbolsReady = false;
		}

		/** @brief Feature short name for a source file, "Core" outside src/Features. */
		std::string FeatureOfFile(std::string_view a_file)
		{
			std::string lower(a_file);
			std::ranges::transform(lower, lower.begin(), [](char c) { return c == '/' ? '\\' : static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
			constexpr std::string_view kFeatures = "\\src\\features\\";
			const auto at = lower.rfind(kFeatures);
			if (at == std::string::npos)
				return "Core";
			std::string component = lower.substr(at + kFeatures.size());
			component = component.substr(0, component.find_first_of("\\."));
			if (component == "ibl")
				component = "imagebasedlighting";

			// Exact short name, else the longest short name the file name starts with (InteriorSunOpenings -> InteriorSun)
			std::string best;
			for (auto* feature : Feature::GetFeatureList()) {
				const auto shortName = feature->GetShortName();
				std::string key(shortName);
				std::ranges::transform(key, key.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
				if (key == component)
					return shortName;
				if (component.starts_with(key) && key.size() > best.size())
					best = shortName;
			}
			return best.empty() ? std::string("Core") : best;
		}

		/** @brief Name and feature of a CommunityShaders.dll function; resolved once per RVA. Sampler thread only. */
		const Symbol& Resolve(uintptr_t a_selfBase, uintptr_t a_rva)
		{
			auto [it, inserted] = symbols.try_emplace(a_rva);
			if (!inserted || !LoadSymbols(a_selfBase))
				return it->second;
			lastSymbolUse = std::chrono::steady_clock::now();

			const DWORD64 address = a_selfBase + a_rva;
			alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512]{};
			auto* info = reinterpret_cast<SYMBOL_INFO*>(buffer);
			info->SizeOfStruct = sizeof(SYMBOL_INFO);
			info->MaxNameLen = 512;
			DWORD64 displacement = 0;
			if (SymFromAddr(symbolHandle, address, &displacement, info)) {
				std::string name(info->Name, info->NameLen);
				constexpr std::string_view kAnonymous = "`anonymous namespace'::";
				for (auto pos = name.find(kAnonymous); pos != std::string::npos; pos = name.find(kAnonymous))
					name.erase(pos, kAnonymous.size());
				it->second.name = std::move(name);
			}
			IMAGEHLP_LINE64 line{};
			line.SizeOfStruct = sizeof(line);
			DWORD lineDisplacement = 0;
			if (SymGetLineFromAddr64(symbolHandle, address, &lineDisplacement, &line) && line.FileName)
				it->second.feature = FeatureOfFile(line.FileName);
			return it->second;
		}

		/** @brief Row key of a CommunityShaders.dll function: its RVA, then its name when the PDB has it. */
		std::string CsKey(std::string_view a_tag, uintptr_t a_rva, const Symbol& a_symbol)
		{
			return a_symbol.name.empty() ? std::format("{}CS+0x{:X}", a_tag, a_rva) : std::format("{}CS+0x{:X} {}", a_tag, a_rva, a_symbol.name);
		}

		// Accumulation window: opened when the profiler becomes active or on Reset(), never decayed
		std::chrono::steady_clock::time_point windowStart;
		uint32_t windowStartFrame = 0;
		bool windowOpen = false;

		uint32_t CurrentFrame()
		{
			return globals::state ? globals::state->frameCountAtomic.load(std::memory_order_relaxed) : 0u;
		}

		/** Clears every count and starts a new window. Caller holds lock. */
		void OpenWindow()
		{
			total = 0.0;
			render = 0.0;
			for (auto* counts : { &phases, &leafModules, &stackModules, &engineFunctions, &engineInclusive, &csFunctions, &csInclusive, &csSelf, &engineSelf, &featureSelf })
				counts->clear();
			windowStart = std::chrono::steady_clock::now();
			windowStartFrame = CurrentFrame();
			windowOpen = true;
		}

		void Run()
		{
			SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
			const HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_LIMITED_INFORMATION, FALSE, mainThreadId);
			if (!thread) {
				logger::warn("[MainThreadSampler] cannot open the main thread ({}); sampling off", GetLastError());
				return;
			}
			HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, kHighResolutionTimer, TIMER_ALL_ACCESS);
			if (!timer)
				timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);

			std::vector<uint8_t> stackCopy(kStackCopyBytes);
			std::array<uintptr_t, kMaxFrames> frames{};
			std::vector<ModuleRange> modules = EnumerateModules();
			auto lastModuleRefresh = std::chrono::steady_clock::now();
			std::optional<REL::Offset2ID> offsets;

			const uintptr_t exeBase = REL::Module::get().base();
			HMODULE self = nullptr;
			GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&RegisterMainThread), &self);
			const auto selfBase = reinterpret_cast<uintptr_t>(self);
			const uint64_t renderId = REL::RelocationID(35560, 36559).id();
			const uint64_t updateId = REL::RelocationID(35565, 36564).id();
			const uintptr_t updateStart = REL::RelocationID(35565, 36564).address();
			logger::info("[MainThreadSampler] ready, main thread {}, render ID {}, update ID {}", mainThreadId, renderId, updateId);

			while (true) {
				if (!globals::profiler || !globals::profiler->IsActive()) {
					// The next active stretch starts a fresh window
					if (windowOpen) {
						std::lock_guard guard(lock);
						windowOpen = false;
					}
					if (symbolsReady && std::chrono::steady_clock::now() - lastSymbolUse > kSymbolIdleRelease)
						ReleaseSymbols();
					Sleep(100);
					continue;
				}
				if (timer) {
					LARGE_INTEGER due{};
					due.QuadPart = -kIntervalHundredNs;
					if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
						WaitForSingleObject(timer, 50);
					else
						Sleep(4);
				} else {
					Sleep(4);
				}

				// While the main thread is suspended: no allocation, no locks, no module or function table lookups
				if (SuspendThread(thread) == static_cast<DWORD>(-1))
					continue;
				CONTEXT context{};
				context.ContextFlags = CONTEXT_FULL;
				size_t copied = 0;
				uintptr_t rsp = 0;
				if (GetThreadContext(thread, &context) && context.Rsp < stackHigh && context.Rsp > stackHigh - kMaxStackBytes) {
					rsp = static_cast<uintptr_t>(context.Rsp);
					copied = CopyStack(rsp, stackCopy.data());
				}
				ResumeThread(thread);
				if (!copied)
					continue;

				const size_t count = Walk(context, rsp, stackCopy.data(), copied, frames.data());
				if (!count)
					continue;

				const auto now = std::chrono::steady_clock::now();
				if (now - lastModuleRefresh > std::chrono::seconds(10)) {
					modules = EnumerateModules();
					lastModuleRefresh = now;
				}
				if (!offsets)
					offsets.emplace();

				// Resolve every frame: module, and for SkyrimSE.exe frames the function's Address Library ID
				std::array<const ModuleRange*, kMaxFrames> frameModules{};
				std::array<uint64_t, kMaxFrames> frameIds{};
				std::array<uintptr_t, kMaxFrames> csStarts{};  // RVA of the CommunityShaders.dll function, 0 elsewhere
				bool isRender = false;
				size_t updateFrame = SIZE_MAX;
				for (size_t i = 0; i < count; ++i) {
					// return addresses point after the call; step back into it
					const uintptr_t address = frames[i] - (i ? 1 : 0);
					frameModules[i] = FindModule(modules, address);
					if (frameModules[i] && frameModules[i]->base == exeBase) {
						const uintptr_t start = FunctionStart(address);
						frameIds[i] = NearestId(*offsets, (start ? start : address) - exeBase);
						if (frameIds[i] == renderId)
							isRender = true;
						if (frameIds[i] == updateId && updateFrame == SIZE_MAX)
							updateFrame = i;
					} else if (frameModules[i] && frameModules[i]->base == selfBase) {
						const uintptr_t start = FunctionStart(address);
						csStarts[i] = (start ? start : address) - selfBase;
					}
				}

				const auto describe = [&](size_t i) {
					if (!frameModules[i])
						return std::string("(no module)");
					if (frameIds[i])
						return std::format("ID {}", frameIds[i]);
					return frameModules[i]->name;
				};
				const std::string tag = isRender ? "render: " : "game: ";

				std::string phase;
				if (updateFrame == SIZE_MAX)
					phase = "(outside Main::Update)";
				else if (updateFrame == 0)
					phase = "Main::Update itself";
				else
					phase = std::format("Main::Update+0x{:X} -> {}", frames[updateFrame] - 1 - updateStart, describe(updateFrame - 1));

				std::string engine;
				for (size_t i = 0; i < count; ++i) {
					if (frameIds[i]) {
						engine = std::format("ID {}", frameIds[i]);
						break;
					}
				}

				// Names resolved before the lock: a new function can wait on the PDB
				std::array<const Symbol*, kMaxFrames> csSymbols{};
				for (size_t i = 0; i < count; ++i) {
					if (csStarts[i])
						csSymbols[i] = &Resolve(selfBase, csStarts[i]);
				}

				std::string csInnermost;
				for (size_t i = 0; i < count; ++i) {
					if (csStarts[i]) {
						csInnermost = CsKey("", csStarts[i], *csSymbols[i]);
						break;
					}
				}

				// Self: skip C runtime frames on top, then the first frame names the code that was running
				size_t selfFrame = 0;
				while (selfFrame < count && frameModules[selfFrame] && IsRuntimeModule(frameModules[selfFrame]->name))
					++selfFrame;

				std::lock_guard guard(lock);
				if (!windowOpen)
					OpenWindow();
				total += 1.0;
				if (isRender)
					render += 1.0;
				phases[tag + phase] += 1.0;
				leafModules[tag + (frameModules[0] ? frameModules[0]->name : std::string("(no module)"))] += 1.0;
				if (!engine.empty())
					engineFunctions[tag + engine] += 1.0;
				if (!csInnermost.empty())
					csFunctions[tag + csInnermost] += 1.0;
				if (selfFrame < count) {
					if (csStarts[selfFrame]) {
						csSelf[CsKey(tag, csStarts[selfFrame], *csSymbols[selfFrame])] += 1.0;
						if (!csSymbols[selfFrame]->feature.empty())
							featureSelf[csSymbols[selfFrame]->feature] += 1.0;
					} else if (frameIds[selfFrame])
						engineSelf[std::format("{}ID {}", tag, frameIds[selfFrame])] += 1.0;
				}
				// Inclusive: each engine ID and CS function once per sample, however deep the recursion
				std::array<uint64_t, kMaxFrames> seenKeys{};
				size_t seenKeyCount = 0;
				for (size_t i = 0; i < count; ++i) {
					const uint64_t key = frameIds[i] ? frameIds[i] : (csStarts[i] ? (csStarts[i] | (1ull << 63)) : 0);
					if (!key || std::find(seenKeys.begin(), seenKeys.begin() + seenKeyCount, key) != seenKeys.begin() + seenKeyCount)
						continue;
					seenKeys[seenKeyCount++] = key;
					if (frameIds[i])
						engineInclusive[std::format("{}ID {}", tag, frameIds[i])] += 1.0;
					else
						csInclusive[CsKey(tag, csStarts[i], *csSymbols[i])] += 1.0;
				}
				std::array<const ModuleRange*, kMaxFrames> seen{};
				size_t seenCount = 0;
				for (size_t i = 0; i < count; ++i) {
					const auto* module = frameModules[i];
					if (!module || std::find(seen.begin(), seen.begin() + seenCount, module) != seen.begin() + seenCount)
						continue;
					seen[seenCount++] = module;
					stackModules[tag + module->name] += 1.0;
				}
			}
		}

		std::vector<Row> Top(const Counts& a_counts, size_t a_top)
		{
			std::vector<Row> rows;
			rows.reserve(a_counts.size());
			for (const auto& [name, samples] : a_counts)
				rows.push_back({ name, samples });
			std::ranges::sort(rows, std::greater{}, &Row::samples);
			if (rows.size() > a_top)
				rows.resize(a_top);
			return rows;
		}
	}

	void RegisterMainThread()
	{
		std::call_once(started, [] {
			stackHigh = reinterpret_cast<uintptr_t>(reinterpret_cast<const NT_TIB*>(NtCurrentTeb())->StackBase);
			mainThreadId = GetCurrentThreadId();
			std::thread(Run).detach();
		});
	}

	void Reset()
	{
		std::lock_guard guard(lock);
		OpenWindow();
	}

	Report Snapshot(size_t a_top)
	{
		std::lock_guard guard(lock);
		Report report;
		report.total = total;
		report.render = render;
		if (windowOpen) {
			report.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - windowStart).count();
			report.frames = CurrentFrame() - windowStartFrame;
		}
		report.phases = Top(phases, a_top);
		report.leafModules = Top(leafModules, a_top);
		report.stackModules = Top(stackModules, a_top);
		report.engineFunctions = Top(engineFunctions, a_top);
		report.engineInclusive = Top(engineInclusive, a_top);
		report.csFunctions = Top(csFunctions, a_top);
		report.csInclusive = Top(csInclusive, a_top);
		report.csSelf = Top(csSelf, a_top);
		report.engineSelf = Top(engineSelf, a_top);
		report.featureSelf = Top(featureSelf, a_top);
		return report;
	}

	std::unordered_map<std::string, double> FeatureSelfMs()
	{
		std::lock_guard guard(lock);
		std::unordered_map<std::string, double> result;
		if (!windowOpen || total < 1.0)
			return result;
		const uint32_t frames = CurrentFrame() - windowStartFrame;
		if (!frames)
			return result;
		const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - windowStart).count();
		const double frameMs = seconds * 1000.0 / frames;
		for (const auto& [feature, samples] : featureSelf)
			result.emplace(feature, samples / total * frameMs);
		return result;
	}
}
