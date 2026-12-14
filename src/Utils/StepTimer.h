#pragma once

#include <array>
#include <chrono>
#include <format>
#include <string>

namespace Util
{
	/**
	 * @brief Times the steps of one call and logs them when the whole call is slow.
	 *
	 * Hitch reports name the DLL but not the step: a slow frame logs "[Slow hook] <name> N ms: step X ms, ...".
	 * Time after the last Mark is the total minus the listed steps.
	 */
	class StepTimer
	{
	public:
		using Clock = std::chrono::steady_clock;

		/**
		 * @param a_name Label written in the log line; must outlive the timer (a string literal).
		 * @param a_reportMs The call is logged when it takes this long or longer.
		 */
		explicit StepTimer(const char* a_name, double a_reportMs = 50.0) noexcept :
			name(a_name), reportMs(a_reportMs) {}

		StepTimer(const StepTimer&) = delete;
		StepTimer& operator=(const StepTimer&) = delete;

		/** @brief Ends the current step; a_step must outlive the timer (a string literal). */
		void Mark(const char* a_step) noexcept
		{
			const auto now = Clock::now();
			if (count < steps.size())
				steps[count++] = { a_step, std::chrono::duration<double, std::milli>(now - last).count() };
			last = now;
		}

		~StepTimer()
		{
			const double total = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
			if (total < reportMs)
				return;
			try {
				std::string breakdown;
				for (size_t i = 0; i < count; ++i)
					breakdown += std::format("{}{} {:.0f} ms", i ? ", " : "", steps[i].first, steps[i].second);
				logger::warn("[Slow hook] {} {:.0f} ms: {}", name, total, breakdown);
			} catch (...) {
			}
		}

	private:
		const char* name;
		double reportMs;
		Clock::time_point start = Clock::now();
		Clock::time_point last = start;
		std::array<std::pair<const char*, double>, 12> steps{};
		size_t count = 0;
	};
}
