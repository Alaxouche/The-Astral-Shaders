#include "ShadowMeshExclusions.h"

#include "CSEditor/LightPicker.h"
#include "Globals.h"
#include "I18n/I18n.h"
#include "Utils/AssetPath.h"
#include "Utils/FileSystem.h"
#include "Utils/Format.h"
#include "Utils/UI.h"

#include <imgui_stdlib.h>

#define I18N_KEY_PREFIX "feature.light_limit_fix.shadow_meshes."

namespace ShadowMeshExclusions
{
	namespace
	{
		using MeshPaths = std::set<std::string>;

		const std::filesystem::path directory{ R"(Data\SKSE\Plugins\CommunityShaders\LightLimitFix\ShadowMeshExclusions)" };
		constexpr std::string_view context = "point-light shadow mesh exclusions";

		struct Catalog
		{
			std::map<std::string, MeshPaths> files;
			std::vector<std::string> invalidFiles;
			MeshPaths unresolved;
			std::vector<RE::NiPointer<RE::NiNode>> models;
			std::unordered_set<const RE::BSGraphics::TriShape*> shapes;
			std::unordered_set<const RE::NiSkinData*> skins;
		};

		std::atomic<std::shared_ptr<const Catalog>> catalog{ std::make_shared<Catalog>() };
		std::atomic<bool> active{ false };
		std::atomic<bool> refresh{ false };
		std::atomic<uint64_t> skippedDraws{ 0 };

		/** @brief Canonical mesh-relative NIF path used by both JSON files and the picker; empty when invalid. */
		std::string MeshPath(const std::string& a_path)
		{
			auto rooted = Util::NormalizeMeshPath(a_path);
			if (!Util::IsValidMeshPath(rooted))
				return {};
			return Util::ToForwardSlashes(rooted.substr(Util::kMeshFolder.size() + 1));
		}

		/** @brief Reads one exclusion file as a unit, so a malformed file is reported whole and kept for its author. */
		std::optional<MeshPaths> ReadMeshes(const json& a_document)
		{
			const auto meshes = a_document.find("meshes");
			if (meshes == a_document.end() || !meshes->is_array())
				return std::nullopt;
			MeshPaths result;
			for (const auto& mesh : *meshes) {
				if (!mesh.is_string())
					return std::nullopt;
				auto path = MeshPath(mesh.get<std::string>());
				if (path.empty())
					return std::nullopt;
				result.insert(std::move(path));
			}
			return result;
		}

		/** @brief Adds or removes a normalized mesh path in an existing exclusion document. */
		bool UpdateMeshList(json& a_document, const std::string& a_mesh, bool a_add)
		{
			const auto meshes = ReadMeshes(a_document);
			if (!meshes)
				return false;
			auto& entries = a_document["meshes"];
			if (a_add && !meshes->contains(a_mesh))
				entries.push_back("Data/Meshes/" + a_mesh);
			else if (!a_add)
				std::erase_if(entries.get_ref<json::array_t&>(), [&](const auto& entry) { return MeshPath(entry.template get<std::string>()) == a_mesh; });
			return true;
		}

		void LoadModel(Catalog& a_next, const std::string& a_path)
		{
			RE::NiPointer<RE::NiNode> root;
			auto model = "meshes/" + a_path;
			std::ranges::replace(model, '/', '\\');
			RE::BSModelDB::DBTraits::ArgsType args{};
			if (RE::BSModelDB::Demand(model.c_str(), root, args) != RE::BSResource::ErrorCode::kNone || !root) {
				a_next.unresolved.insert(a_path);
				return;
			}
			bool drawable = false;
			RE::BSVisit::TraverseScenegraphGeometries(root.get(), [&](RE::BSGeometry* a_geometry) {
				const auto& data = a_geometry->GetGeometryRuntimeData();
				if (data.rendererData) {
					a_next.shapes.insert(data.rendererData);
					drawable = true;
				}
				if (data.skinInstance && data.skinInstance->skinData) {
					a_next.skins.insert(data.skinInstance->skinData.get());
					drawable = true;
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			if (drawable)
				a_next.models.push_back(std::move(root));  // Keeps the shared shape and skin identities alive across cell unloads.
			else
				a_next.unresolved.insert(a_path);
		}

		std::filesystem::path TargetFile(std::string a_name)
		{
			if (a_name.empty() || a_name != Util::FileHelpers::SanitizeFileName(a_name))
				return {};
			const auto stem = a_name.substr(0, a_name.find('.'));
			if (stem.empty() || Util::FileHelpers::SanitizeFileName(stem) != stem)
				return {};
			auto file = Util::PathHelpers::FromUtf8(a_name);
			if (!Util::IEquals(Util::PathHelpers::ToUtf8(file.extension()), ".json"))
				file += L".json";
			return directory / file;
		}

		bool EditFile(const std::filesystem::path& a_file, const std::string& a_mesh, bool a_add)
		{
			std::error_code error;
			const bool exists = std::filesystem::exists(a_file, error);
			if (error || (!exists && !a_add))
				return false;
			if (!exists) {
				std::filesystem::create_directories(directory, error);
				if (error)
					return false;
			}
			auto document = exists ? Util::FileHelpers::ReadJsonFile(a_file, context) :
			                         std::optional<json>(json{ { "meshes", json::array() } });
			if (!document || !UpdateMeshList(*document, a_mesh, a_add))
				return false;
			if (!Util::FileHelpers::WriteJsonAtomically(a_file, *document, 2, context))
				return false;
			Reload();
			return true;
		}
	}

	void Reload()
	{
		auto next = std::make_shared<Catalog>();
		MeshPaths combined;
		try {
			if (std::filesystem::exists(directory)) {
				for (const auto& entry : std::filesystem::directory_iterator(directory)) {
					const auto& file = entry.path();
					if (entry.is_directory() || !Util::IEquals(Util::PathHelpers::ToUtf8(file.extension()), ".json"))
						continue;
					auto document = Util::FileHelpers::ReadJsonFile(file, context);
					auto meshes = document ? ReadMeshes(*document) : std::nullopt;
					auto name = Util::PathHelpers::ToUtf8(file.filename());
					if (!meshes) {
						logger::warn("[LLF] Invalid shadow mesh exclusion file '{}'", name);
						next->invalidFiles.push_back(std::move(name));
						continue;
					}
					combined.insert(meshes->begin(), meshes->end());
					next->files.emplace(std::move(name), std::move(*meshes));
				}
			}
		} catch (const std::filesystem::filesystem_error& e) {
			logger::warn("[LLF] Could not scan shadow mesh exclusions: {}", e.what());
			return;
		}
		for (const auto& path : combined)
			LoadModel(*next, path);
		const auto previous = catalog.exchange(next);
		active.store(!next->shapes.empty() || !next->skins.empty(), std::memory_order_release);
		if (previous->shapes != next->shapes || previous->skins != next->skins)
			refresh.store(true, std::memory_order_release);
		if (!next->files.empty())
			logger::info("[LLF] Shadow mesh exclusions: {} file(s), {} mesh(es) resolved, {} unresolved", next->files.size(), next->models.size(), next->unresolved.size());
	}

	bool ShouldSkip(const RE::BSRenderPass* a_pass)
	{
		if (!active.load(std::memory_order_acquire) || !a_pass || !a_pass->geometry)
			return false;
		const auto* accumulator = *globals::game::currentAccumulator.get();
		if (!accumulator)
			return false;
		const auto renderMode = static_cast<uint32_t>(accumulator->GetRuntimeData().renderMode);
		using RenderMode = RE::BSShaderAccumulator::RENDER_MODE;
		if (renderMode != static_cast<uint32_t>(RenderMode::kShadowMapPb) && renderMode != static_cast<uint32_t>(RenderMode::kShadowMapCube))
			return false;
		const auto current = catalog.load();
		const auto& data = a_pass->geometry->GetGeometryRuntimeData();
		if (!current->shapes.contains(data.rendererData) && !(data.skinInstance && current->skins.contains(data.skinInstance->skinData.get())))
			return false;
		skippedDraws.fetch_add(1, std::memory_order_relaxed);
		return true;
	}

	bool ConsumeShadowRefresh()
	{
		return refresh.exchange(false, std::memory_order_acq_rel);
	}

	bool IsActive()
	{
		return active.load(std::memory_order_acquire);
	}

	void DrawSettings()
	{
		static LightPicker picker;
		static std::string mesh;
		static std::string filename = "MyExclusions.json";
		static bool writeFailed = false;
		ImGui::TextWrapped("%s", T(TKEY("description"), "Meshes in these lists stop casting point-light shadows. Each JSON file contains a meshes array of NIF paths relative to the meshes folder."));
		ImGui::TextWrapped("%s", Util::PathHelpers::ToUtf8(directory).c_str());
		if (Util::Button(T(TKEY("reload"), "Reload lists")))
			Reload();

		ImGui::InputText(T(TKEY("filename"), "JSON filename"), &filename);
		ImGui::InputText(T(TKEY("mesh_path"), "NIF path"), &mesh);
		if (Util::Button(T("feature.light_editor.select_mesh", "Select Mesh")))
			picker.BeginPick();
		if (picker.IsPicking()) {
			int mode = static_cast<int>(picker.pickMode);
			ImGui::RadioButton(T("feature.light_editor.pick_mode_collision", "Collision"), &mode, 0);
			ImGui::SameLine();
			ImGui::RadioButton(T("feature.light_editor.pick_mode_effect", "Effect mesh"), &mode, 1);
			if (mode != static_cast<int>(picker.pickMode)) {
				picker.pickMode = static_cast<LightPicker::PickMode>(mode);
				picker.InvalidateHover();
			}
			ImGui::TextWrapped("%s", T(TKEY("pick_hint"), "Click a mesh in the world. Right-click or press Escape to cancel."));
			picker.Update();
			if (auto hit = picker.TakeResult(); hit.valid)
				mesh = hit.modelPath;
		}
		const auto target = TargetFile(filename);
		const auto normalized = MeshPath(mesh);
		{
			Util::DisableGuard disabled(target.empty() || normalized.empty());
			if (Util::Button(T(TKEY("add"), "Add mesh to JSON")))
				writeFailed = !EditFile(target, normalized, true);
		}
		if (writeFailed)
			ImGui::TextWrapped("%s", T(TKEY("write_failed"), "Could not update the file. Check its JSON format and write permissions."));

		static Util::ConfirmationPopup removeFilePopup;
		static std::string pendingRemoval;
		const auto drawRemoveFile = [&](const std::string& a_name) {
			ImGui::SameLine();
			if (ImGui::SmallButton(T(TKEY("remove"), "Remove"))) {
				pendingRemoval = a_name;
				removeFilePopup.title = T(TKEY("remove_file"), "Remove JSON file");
				removeFilePopup.message = std::vformat(T(TKEY("confirm_remove_file"), "Are you sure you want to delete {} and all its mesh exclusions?"), std::make_format_args(a_name));
				removeFilePopup.confirmLabel = T(TKEY("remove"), "Remove");
				removeFilePopup.focus = Util::ConfirmationPopup::Focus::Cancel;
				removeFilePopup.Request();
			}
		};
		const auto current = catalog.load();
		for (const auto& name : current->invalidFiles) {
			ImGui::PushID(name.c_str());
			ImGui::TextWrapped(T(TKEY("invalid"), "Invalid mesh list: %s"), name.c_str());
			drawRemoveFile(name);
			ImGui::PopID();
		}
		for (const auto& path : current->unresolved)
			ImGui::TextWrapped(T(TKEY("unresolved"), "Could not resolve mesh: %s"), path.c_str());
		for (const auto& [name, paths] : current->files) {
			ImGui::PushID(name.c_str());
			const bool expanded = ImGui::TreeNodeEx("##file", ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanLabelWidth, "%s (%zu)", name.c_str(), paths.size());  // i18n-ignore: file name and count
			drawRemoveFile(name);
			if (expanded) {
				ImGui::TreePush("##file");
				for (const auto& path : paths) {
					ImGui::PushID(path.c_str());
					if (ImGui::SmallButton(T(TKEY("remove"), "Remove")))
						writeFailed = !EditFile(directory / Util::PathHelpers::FromUtf8(name), path, false);
					ImGui::SameLine();
					ImGui::TextWrapped("%s", path.c_str());
					ImGui::PopID();
				}
				ImGui::TreePop();
			}
			ImGui::PopID();
		}
		if (removeFilePopup.Draw()) {
			const auto file = directory / Util::PathHelpers::FromUtf8(pendingRemoval);
			writeFailed = !::DeleteFileW(file.c_str());
			if (writeFailed)
				logger::warn("[LLF] Could not remove shadow mesh list '{}' (Win32 error {})", pendingRemoval, ::GetLastError());
			Reload();
		}
		ImGui::TextDisabled(T(TKEY("skipped_draws"), "Excluded shadow draws so far: %llu"), static_cast<unsigned long long>(skippedDraws.load(std::memory_order_relaxed)));
	}
}

#undef I18N_KEY_PREFIX
