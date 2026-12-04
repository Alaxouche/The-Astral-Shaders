#pragma once

#include <string_view>

struct ImGuiWindow;

/**
 * Glyphs on the section headers of feature pages.
 *
 * Feature pages open their sections with ImGui::TreeNode, TreeNodeEx or CollapsingHeader, which all end in
 * ImGui::TreeNodeBehavior. A detour on it pads the label of each top-level section drawn inside a Scope and
 * draws a Tabler glyph in the gap, chosen from the label's words. The node's ID is untouched, so open states
 * and the scene settings catalog see the same nodes as before.
 */
namespace SectionIcons
{
	/**
	 * @brief Detours ImGui::TreeNodeBehavior. Idempotent; call on the render thread before the first menu frame.
	 * @return True when the detour is attached.
	 */
	bool Install();

	/**
	 * @brief Tabler glyph for a section label, matched on its words; a generic settings glyph when none match.
	 * @param a_label Visible label text, without any "##" suffix.
	 * @return UTF-8 glyph, always below U+FFFF.
	 */
	[[nodiscard]] const char* GlyphFor(std::string_view a_label);

	/** @brief While alive, tree nodes at the current window's current tree depth get a section glyph. Nestable. */
	class Scope
	{
	public:
		Scope();
		~Scope();

		Scope(const Scope&) = delete;
		Scope& operator=(const Scope&) = delete;

	private:
		bool previousArmed;
		ImGuiWindow* previousWindow;
		int previousDepth;
	};
}
