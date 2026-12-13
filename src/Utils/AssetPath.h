#pragma once

#include "Utils/FileSystem.h"

#include <algorithm>
#include <string>
#include <string_view>

/**
 * Game asset path helpers: resolve model and texture names the way the engine's
 * BSResource loaders do, and validate the rooted result. Mirrors Open Shaders
 * src/Utils/StringUtils.h so ported code keeps the same keys.
 */
namespace Util
{
	/** @brief Lowercases ASCII letters and turns `/` into `\\`, the form game asset paths are compared in. */
	inline std::string ToGameAssetPath(std::string_view a_path)
	{
		std::string path(a_path);
		std::ranges::transform(path, path.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
		std::ranges::replace(path, '/', '\\');
		return path;
	}

	/** @brief Turns every `\\` in @p a_path into `/`, the key form several features store asset paths in. */
	inline std::string ToForwardSlashes(std::string a_path)
	{
		std::ranges::replace(a_path, '\\', '/');
		return a_path;
	}

	/** @brief Folder the game's model loader resolves model names under. */
	constexpr std::string_view kMeshFolder = "meshes";

	/** @brief Folder the game's texture loader resolves texture names under. */
	constexpr std::string_view kTextureFolder = "textures";

	/** @brief Extension the model loader expects. */
	constexpr std::string_view kMeshExtension = ".nif";

	/** @brief Extension the texture loader expects. */
	constexpr std::string_view kTextureExtension = ".dds";

	/** @brief Drops empty and `.` segments from a `\\`-separated path; they name no folder, so the file opened is the same. */
	inline std::string DropRedundantSegments(std::string_view a_path)
	{
		std::string result;
		result.reserve(a_path.size());
		for (std::size_t start = 0; start <= a_path.size();) {
			const auto end = std::min(a_path.find('\\', start), a_path.size());
			const auto segment = a_path.substr(start, end - start);
			if (!segment.empty() && segment != ".") {
				if (!result.empty())
					result += '\\';
				result += segment;
			}
			start = end + 1;
		}
		return result;
	}

	/** @brief Resolves @p a_path as BSResource::PrepareName does for @p a_folder, returning the rooted `\\` form; does not validate. */
	inline std::string ResolveGameAssetPath(std::string_view a_path, std::string_view a_folder)
	{
		std::string path = DropRedundantSegments(ToGameAssetPath(a_path));
		const std::string prefix = std::string(a_folder) + '\\';
		if (path.empty())
			return prefix;
		if (path.front() == a_folder.front()) {
			if (path.starts_with(prefix))
				return path;
			return prefix + path;
		}
		for (std::size_t position = 1; position + a_folder.size() < path.size(); ++position)
			if (path[position - 1] == '\\' && path.compare(position, a_folder.size(), a_folder) == 0 &&
				path[position + a_folder.size()] == '\\')
				return path.substr(position);
		return prefix + path;
	}

	/** @brief True when @p a_segment names a reserved Windows device, compared by the stem before its first dot. */
	inline bool IsWindowsDeviceName(std::string_view a_segment)
	{
		const auto stem = a_segment.substr(0, a_segment.find('.'));
		if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul")
			return true;
		return stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) && stem[3] >= '1' && stem[3] <= '9';
	}

	/** @brief True when @p a_rootedPath is a valid rooted `a_folder\\` path ending in @p a_extension, below MAX_PATH, with no control or reserved characters, dot/space-ending segments or Windows device names. */
	inline bool IsValidGameAssetPath(std::string_view a_rootedPath, std::string_view a_folder, std::string_view a_extension) noexcept
	{
		if (a_rootedPath.size() <= a_folder.size() || a_rootedPath.compare(0, a_folder.size(), a_folder) != 0 ||
			a_rootedPath[a_folder.size()] != '\\' || !a_rootedPath.ends_with(a_extension) || a_rootedPath.size() >= MAX_PATH)
			return false;
		for (const char c : a_rootedPath)
			if (static_cast<unsigned char>(c) < ' ' || std::string_view(":*?\"<>|").find(c) != std::string_view::npos)
				return false;
		const std::string_view relative = a_rootedPath.substr(a_folder.size() + 1);
		for (std::string_view rest = relative;;) {
			const auto separator = rest.find('\\');
			const auto segment = rest.substr(0, separator);
			if (!IsSinglePathComponent(segment) || segment.ends_with('.') || segment.ends_with(' ') ||
				IsWindowsDeviceName(segment))
				return false;
			if (separator == std::string_view::npos)
				break;
			rest.remove_prefix(separator + 1);
		}
		const auto lastSeparator = relative.rfind('\\');
		return relative.substr(lastSeparator == std::string_view::npos ? 0 : lastSeparator + 1) != a_extension;
	}

	/** @brief Resolves a model name the way the game's model loader does, returning the rooted `meshes\\` form. */
	inline std::string NormalizeMeshPath(std::string_view a_path)
	{
		return ResolveGameAssetPath(a_path, kMeshFolder);
	}

	/** @brief True when @p a_path is a valid rooted `meshes\\...nif` model path. */
	inline bool IsValidMeshPath(std::string_view a_path) noexcept
	{
		return IsValidGameAssetPath(a_path, kMeshFolder, kMeshExtension);
	}

	/** @brief Resolves a texture name the way the game's texture loader does, returning the rooted `textures\\` form. */
	inline std::string NormalizeTexturePath(std::string_view a_path)
	{
		return ResolveGameAssetPath(a_path, kTextureFolder);
	}

	/** @brief True when @p a_path is a valid rooted `textures\\...dds` texture path. */
	inline bool IsValidTexturePath(std::string_view a_path) noexcept
	{
		return IsValidGameAssetPath(a_path, kTextureFolder, kTextureExtension);
	}
}
