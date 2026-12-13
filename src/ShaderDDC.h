#pragma once

#include <array>
#include <cstdint>
#include <d3dcompiler.h>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ShaderDDC
{
	using Digest = std::array<uint8_t, 32>;

	struct InFlight;

	/**
	 * @brief One compile request in the content-addressed shader cache.
	 *
	 * The primary key covers the source closure, macros, profile, entry point and flags. Many permutations
	 * differ only by macros the shader never tests (vertex-only descriptor bits in a pixel shader, flags a
	 * Water pixel shader ignores), so they preprocess to the same text and compile to the same bytecode.
	 * LoadSameSource() finds those through a second key taken over the preprocessed text, so each distinct
	 * shader compiles once: measured 87% of Water, 50% of Effect pixel shaders and about half of all
	 * compile time on the fork's shader set.
	 */
	class Entry
	{
	public:
		Entry(std::filesystem::path a_source, std::filesystem::path a_includeRoot, std::wstring_view a_group,
			const D3D_SHADER_MACRO* a_macros, std::string_view a_entryPoint, std::string_view a_profile,
			uint32_t a_flags, uint32_t a_stripFlags, std::wstring_view a_extension);
		~Entry();

		Entry(const Entry&) = delete;
		Entry& operator=(const Entry&) = delete;

		[[nodiscard]] const std::wstring& GetPath() const { return path; }
		[[nodiscard]] winrt::com_ptr<ID3DBlob> Load() const;

		/**
		 * @brief Returns a blob compiled from identical preprocessed source, after Load() missed.
		 *
		 * Waits for another thread compiling the same text. On a miss this entry owns the compile: the
		 * caller compiles and calls Store(), which shares the result; otherwise the destructor releases
		 * the waiters. A hit is also saved under this entry's own key so the next launch skips the
		 * preprocess. Debug compiles skip this: their blobs carry source paths and line numbers.
		 */
		[[nodiscard]] winrt::com_ptr<ID3DBlob> LoadSameSource();

		/** @brief Saves the blob under this entry's key and, after LoadSameSource(), under its content key. */
		bool Store(ID3DBlob* a_blob);

	private:
		void Publish(ID3DBlob* a_blob);

		std::filesystem::path source;
		std::filesystem::path includeRoot;
		Digest sourceDigest{};
		std::wstring path;
		std::wstring group;
		std::wstring extension;
		std::string entryPoint;
		std::string profile;
		uint32_t flags = 0;
		uint32_t stripFlags = 0;
		std::vector<std::pair<std::string, std::optional<std::string>>> macros;
		std::wstring contentPath;
		std::shared_ptr<InFlight> owned;
	};

	void InvalidateSources();
	void RemoveLegacyCache();
	void Trim();
}
