// Copyright (c) 2005, Rodrigo Braz Monteiro
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//   * Redistributions of source code must retain the above copyright notice,
//     this list of conditions and the following disclaimer.
//   * Redistributions in binary form must reproduce the above copyright notice,
//     this list of conditions and the following disclaimer in the documentation
//     and/or other materials provided with the distribution.
//   * Neither the name of the Aegisub Group nor the names of its contributors
//     may be used to endorse or promote products derived from this software
//     without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
// Aegisub Project http://www.aegisub.org/

#pragma once

#include <libaegisub/utf_offset_map.h>

#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef __WXMSW__
#include <wx/textctrl.h>
using SubsTextEditCtrlBase = wxTextCtrl;
struct ITextDocument;
class SubsCallTipPopup;
#else
#include <wx/stc/stc.h>
using SubsTextEditCtrlBase = wxStyledTextCtrl;
#endif

class Thesaurus;
class wxMenu;
namespace agi {
	class SpellChecker;
	struct Context;
	namespace ass { struct DialogueToken; }
}

/// Emitted whenever user editing changes the UTF-8 text contents.
/// event.GetInt() != 0 indicates a new undo action boundary.
wxDECLARE_EVENT(EVT_SUBS_TEXT_CHANGED, wxCommandEvent);

/// Emitted whenever the caret or selection range changes.
wxDECLARE_EVENT(EVT_SUBS_SELECTION_CHANGED, wxCommandEvent);

/// Emitted whenever the paragraph text direction mode changes.
/// event.GetInt() holds static_cast<int>(agi::TextDirection).
wxDECLARE_EVENT(EVT_SUBS_DIRECTION_CHANGED, wxCommandEvent);

/// @class SubsTextEditCtrl
/// @brief Subtitle text editor with syntax highlighting, spell checking, calltips,
///        and native RTL/BiDi support on Windows (__WXMSW__).
///
/// All public text/selection/word-bound positions are UTF-8 byte offsets.
class SubsTextEditCtrl final : public SubsTextEditCtrlBase {
	/// Backend spellchecker to use
	std::unique_ptr<agi::SpellChecker> spellchecker;

	/// Backend thesaurus to use
	std::unique_ptr<Thesaurus> thesaurus;

	/// Project context, for splitting lines
	agi::Context *context;

	/// The word right-clicked on, used for spellchecker replacing
	std::string currentWord;

	/// The UTF-8 byte offset and length of the word right-clicked on
	std::pair<int, int> currentWordPos;

	/// Spellchecker suggestions for the last right-clicked word
	std::vector<std::string> sugs;

	/// Thesaurus suggestions for the last right-clicked word
	std::vector<std::string> thesSugs;

	/// Text of the currently shown calltip, to avoid flickering from
	/// pointlessly reshowing the current tip
	std::string calltip_text;

	/// UTF-8 position of the currently shown calltip
	size_t calltip_position = 0;

	/// UTF-8 cursor position which the current calltip is for
	int cursor_pos = -1;

	/// The last seen UTF-8 line text, used to avoid reparsing when possible
	std::string line_text;

	/// Tokenized version of line_text (token lengths are UTF-8 byte lengths)
	std::vector<agi::ass::DialogueToken> tokenized_line;

	/// Whether Shift+Enter inserts a real newline (used by Translation Assistant)
	bool shift_enter_newline = false;

	/// Current base paragraph direction mode
	agi::TextDirection text_direction = agi::TextDirection::Auto;

	/// Caret, anchor, and hit position captured before the native right-click handler can
	/// move them. Opening the context menu must never alter the text selection.
	bool right_click_pending = false;
	int right_click_anchor = 0;
	int right_click_caret = 0;
	int right_click_position = -1;

#ifdef __WXMSW__
	struct StyleCache;
	struct RichEditBatchGuard;

	agi::UtfOffsetMap offset_map;
	ITextDocument *text_doc = nullptr;
	SubsCallTipPopup *calltip_popup = nullptr;
	std::unique_ptr<StyleCache> style_cache;

	bool in_style_update = false;
	bool suppress_text_events = false;
	bool suppress_selection_events = false;
	int batch_depth = 0;
	bool effective_rtl = false;
	bool has_applied_direction = false;

	enum class EditKind { None, Insert, Delete };
	EditKind last_edit_kind = EditKind::None;
	int last_edit_utf8_pos = -1;

	enum class PendingDirSwitch { None, LTR, RTL };
	PendingDirSwitch pending_dir_switch = PendingDirSwitch::None;

	int PositionFromClientPoint(wxPoint pt) const;
	void ApplyParagraphDirection(bool force = false);
	void ReplaceAllAndSync(std::string const& new_text, int sel_start, int sel_end, bool emit_change, bool force_new_undo);
	void ReplaceUtf8Range(int start, int end, std::string_view replacement, bool select_inserted, bool force_new_undo);
	void EmitTextChanged(bool start_action);
	void EmitSelectionChanged();
	void EmitDirectionChanged();
	void CancelCallTip();
	void OnTextChanged(wxCommandEvent &event);
	void OnLeftDClick(wxMouseEvent &event);

	bool MSWOnNotify(int idCtrl, WXLPARAM lParam, WXLPARAM *result) override;
	bool MSWHandleMessage(WXLRESULT *result, WXUINT message, WXWPARAM wParam, WXLPARAM lParam) override;
#else
	void SetSyntaxStyle(int id, wxFont &font, std::string const& name, wxColor const& default_background);
	void OnDoubleClick(wxStyledTextEvent&);
	void OnStcModified(wxStyledTextEvent&);
	void OnStcUpdateUI(wxStyledTextEvent&);
	void RestoreSelection(int anchor, int caret);
#endif

	void OnContextMenu(wxContextMenuEvent &);
	void OnRightDown(wxMouseEvent &);
	void OnUseSuggestion(wxCommandEvent &event);
	void OnSetDicLanguage(wxCommandEvent &event);
	void OnSetThesLanguage(wxCommandEvent &event);
	void OnLoseFocus(wxFocusEvent &event);
	void OnKeyDown(wxKeyEvent &event);

	void Subscribe(std::string const& name);
	void UpdateCallTip();
	void SetStyles();
	void UpdateStyle();

	/// Add the thesaurus suggestions to a menu
	void AddThesaurusEntries(wxMenu &menu);

	/// Add the spell checker suggestions to a menu
	void AddSpellCheckerEntries(wxMenu &menu);

	/// Add the text direction submenu (Auto / LTR / RTL) to a menu
	void AddDirectionEntries(wxMenu &menu);

	/// Generate a languages submenu from a list of locales and a current language
	/// @param base_id ID to use for the first menu item
	/// @param curLang Currently selected language
	/// @param langs Full list of languages
	wxMenu *GetLanguagesMenu(int base_id, wxString const& curLang, wxArrayString const& langs);

public:
	SubsTextEditCtrl(wxWindow* parent, wxSize size, long style, agi::Context *context);
	~SubsTextEditCtrl() override;

	void SetTextTo(std::string const& text);
	std::string GetTextUtf8() const;
	void ClearText();
	void InsertTextUtf8(std::string_view text);
	void SetShiftEnterNewline(bool allow);

	int GetUtf8InsertionPoint() const;
	int GetUtf8SelectionStart() const;
	int GetUtf8SelectionEnd() const;
	void SetUtf8InsertionPoint(int pos);
	void SetUtf8Selection(int start, int end);
	bool HasEditorFocus() const;

	void Paste() override;

	std::pair<int, int> GetBoundsOfWordAtPosition(int pos);

	void SetTextDirection(agi::TextDirection dir, bool save_option = true);
	agi::TextDirection GetTextDirection() const { return text_direction; }
};
