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

#include "subs_edit_ctrl.h"

#ifdef __WXMSW__
// Windows SDK headers must stay isolated to __WXMSW__ and precede dialogue_parser.h
// because wingdi.h defines ERROR as a macro.
#include <wx/msw/wrapwin.h>
#include <richedit.h>
#include <richole.h>
#include <tom.h>
#undef ERROR
#include <wx/dcbuffer.h>
#include <wx/display.h>
#include <wx/popupwin.h>
#endif

#include "ass_dialogue.h"
#include "command/command.h"
#include "compat.h"
#include "format.h"
#include "options.h"
#include "include/aegisub/context.h"
#include "include/aegisub/spellchecker.h"
#include "selection_controller.h"
#include "text_selection_controller.h"
#include "thesaurus.h"
#include "theme.h"
#include "utils.h"

#include <libaegisub/ass/dialogue_parser.h>
#include <libaegisub/calltip_provider.h>
#include <libaegisub/character_count.h>
#include <libaegisub/spellchecker.h>

#include <algorithm>
#include <boost/algorithm/string/predicate.hpp>
#include <boost/algorithm/string/replace.hpp>
#include <functional>

#include <wx/clipbrd.h>
#include <wx/intl.h>
#include <wx/menu.h>
#include <wx/settings.h>

wxDEFINE_EVENT(EVT_SUBS_TEXT_CHANGED, wxCommandEvent);
wxDEFINE_EVENT(EVT_SUBS_SELECTION_CHANGED, wxCommandEvent);
wxDEFINE_EVENT(EVT_SUBS_DIRECTION_CHANGED, wxCommandEvent);

// Maximum number of languages (locales)
// It should be above 100 (at least 242) and probably not more than 1000
#define LANGS_MAX 1000

/// Event ids
// Check menu.h for id range allocation before editing this enum
enum {
	EDIT_MENU_SPLIT_PRESERVE = (wxID_HIGHEST + 1) + 4000,
	EDIT_MENU_SPLIT_ESTIMATE,
	EDIT_MENU_SPLIT_VIDEO,
	EDIT_MENU_COMMENT,
	EDIT_MENU_CUT,
	EDIT_MENU_COPY,
	EDIT_MENU_PASTE,
	EDIT_MENU_SELECT_ALL,
	EDIT_MENU_ADD_TO_DICT,
	EDIT_MENU_REMOVE_FROM_DICT,
	EDIT_MENU_DIR_AUTO,
	EDIT_MENU_DIR_LTR,
	EDIT_MENU_DIR_RTL,
	EDIT_MENU_SUGGESTION,
	EDIT_MENU_SUGGESTIONS,
	EDIT_MENU_THESAURUS = (wxID_HIGHEST + 1) + 5000,
	EDIT_MENU_THESAURUS_SUGS,
	EDIT_MENU_DIC_LANGUAGE = (wxID_HIGHEST + 1) + 6000,
	EDIT_MENU_DIC_LANGS,
	EDIT_MENU_THES_LANGUAGE = EDIT_MENU_DIC_LANGUAGE + LANGS_MAX,
	EDIT_MENU_THES_LANGS
};

#ifdef __WXMSW__

namespace {

constexpr BYTE kRichEditRedUnderlineIndex = 6; // Red in RichEdit 8.0+ underline color table

void CopyFaceName(CHARFORMAT2W &cf, wxString const& face_name) {
	wxString trimmed = face_name;
	if (trimmed.empty())
		trimmed = wxNORMAL_FONT->GetFaceName();
	const wchar_t *src = trimmed.wc_str();
	size_t i = 0;
	for (; i + 1 < LF_FACESIZE && src[i] != L'\0'; ++i)
		cf.szFaceName[i] = src[i];
	cf.szFaceName[i] = L'\0';
}

CHARFORMAT2W MakeBaseCharFormat(wxFont const& font, wxColour const& fg, wxColour const& bg, bool bold, bool underline) {
	CHARFORMAT2W cf{};
	cf.cbSize = sizeof(cf);
	cf.dwMask = CFM_FACE | CFM_SIZE | CFM_BOLD | CFM_ITALIC | CFM_STRIKEOUT |
		CFM_COLOR | CFM_BACKCOLOR | CFM_UNDERLINE | CFM_UNDERLINETYPE;
	cf.yHeight = static_cast<LONG>(font.GetFractionalPointSize() * 20.0);
	CopyFaceName(cf, font.GetFaceName());
	// Leave CFE_AUTOCOLOR / CFE_AUTOBACKCOLOR cleared so explicit colours always win in dark mode.
	if (bold) cf.dwEffects |= CFE_BOLD;
	if (underline) {
		cf.dwEffects |= CFE_UNDERLINE;
		cf.bUnderlineType = CFU_UNDERLINE;
	}
	else {
		cf.bUnderlineType = CFU_UNDERLINENONE;
	}
	cf.crTextColor = RGB(fg.Red(), fg.Green(), fg.Blue());
	cf.crBackColor = RGB(bg.Red(), bg.Green(), bg.Blue());
#if defined(_RICHEDIT_VER) && (_RICHEDIT_VER >= 0x0800)
	cf.bUnderlineColor = 0;
#endif
	return cf;
}

} // namespace

class SubsCallTipPopup final : public wxPopupWindow {
	wxString text_;
	size_t hl_start_ = 0;
	size_t hl_end_ = 0;

	void OnPaint(wxPaintEvent&) {
		wxAutoBufferedPaintDC dc(this);
		const bool dark = app_theme::IsDark();
		const wxColour bg = dark ? app_theme::Colour("Subtitle/Background")
			: wxSystemSettings::GetColour(wxSYS_COLOUR_INFOBK);
		const wxColour fg = dark ? app_theme::Colour("Subtitle/Syntax/Normal")
			: wxSystemSettings::GetColour(wxSYS_COLOUR_INFOTEXT);
		const wxColour hl_fg = dark ? app_theme::Colour("Subtitle/Syntax/Brackets")
			: wxColour(10, 60, 200);

		const wxSize client = GetClientSize();
		dc.SetBackground(wxBrush(bg));
		dc.Clear();

		wxFont normal_font = *wxNORMAL_FONT;
		wxFont bold_font = normal_font.Bold();

		const int pad_x = FromDIP(6);
		const int pad_y = FromDIP(4);
		int x = pad_x;
		int y = pad_y;

		const size_t len = text_.length();
		const size_t hs = std::min(hl_start_, len);
		const size_t he = std::min(std::max(hl_end_, hs), len);

		auto draw_segment = [&](wxString const& seg, wxFont const& f, wxColour const& col) {
			if (seg.empty()) return;
			dc.SetFont(f);
			dc.SetTextForeground(col);
			dc.DrawText(seg, x, y);
			x += dc.GetTextExtent(seg).GetWidth();
		};

		draw_segment(text_.Mid(0, hs), normal_font, fg);
		draw_segment(text_.Mid(hs, he - hs), bold_font, hl_fg);
		draw_segment(text_.Mid(he), normal_font, fg);

		// Draw subtle inner border for light/dark readability if needed
		(void)client;
	}

public:
	explicit SubsCallTipPopup(wxWindow *parent)
	: wxPopupWindow(parent, wxBORDER_SIMPLE)
	{
		SetBackgroundStyle(wxBG_STYLE_PAINT);
		Bind(wxEVT_PAINT, &SubsCallTipPopup::OnPaint, this);
	}

	bool AcceptsFocus() const override { return false; }

	void SetTip(std::string_view utf8_text, size_t hl_start_u8, size_t hl_end_u8) {
		text_ = wxString::FromUTF8Unchecked(utf8_text.data(), utf8_text.size());
		const size_t s_u8 = std::min(hl_start_u8, utf8_text.size());
		const size_t e_u8 = std::min(std::max(hl_end_u8, s_u8), utf8_text.size());
		hl_start_ = wxString::FromUTF8Unchecked(utf8_text.data(), s_u8).length();
		hl_end_ = wxString::FromUTF8Unchecked(utf8_text.data(), e_u8).length();

		wxClientDC dc(this);
		wxFont normal_font = *wxNORMAL_FONT;
		wxFont bold_font = normal_font.Bold();

		const size_t len = text_.length();
		const size_t hs = std::min(hl_start_, len);
		const size_t he = std::min(std::max(hl_end_, hs), len);

		int w = 0;
		int h = 0;
		auto measure = [&](wxString const& seg, wxFont const& f) {
			if (seg.empty()) return;
			dc.SetFont(f);
			wxSize sz = dc.GetTextExtent(seg);
			w += sz.GetWidth();
			h = std::max(h, sz.GetHeight());
		};

		measure(text_.Mid(0, hs), normal_font);
		measure(text_.Mid(hs, he - hs), bold_font);
		measure(text_.Mid(he), normal_font);
		if (h == 0) h = dc.GetCharHeight();

		SetClientSize(wxSize(w + FromDIP(12), h + FromDIP(8)));
		Refresh(false);
	}
};

struct SubsTextEditCtrl::StyleCache {
	std::array<CHARFORMAT2W, 32> formats{};
	CHARFORMAT2W spelling_format{};
};

struct SubsTextEditCtrl::RichEditBatchGuard {
	SubsTextEditCtrl &ctrl;
	HWND hwnd = nullptr;
	bool active = false;
	bool restore_sel = false;
	DWORD prev_mask = 0;
	CHARRANGE saved_sel{0, 0};
	POINT saved_scroll{0, 0};
	bool prev_suppress_text = false;
	bool prev_suppress_sel = false;
	bool suspended_undo = false;
	bool frozen = false;
	long freeze_count = 0;

	RichEditBatchGuard(SubsTextEditCtrl &c, bool restore_selection)
	: ctrl(c)
	, hwnd(static_cast<HWND>(c.GetHandle()))
	, restore_sel(restore_selection)
	{
		if (++ctrl.batch_depth != 1)
			return;

		prev_suppress_text = ctrl.suppress_text_events;
		prev_suppress_sel = ctrl.suppress_selection_events;
		ctrl.suppress_text_events = true;
		ctrl.suppress_selection_events = true;
		if (!hwnd) return;

		prev_mask = static_cast<DWORD>(::SendMessage(hwnd, EM_GETEVENTMASK, 0, 0));
		::SendMessage(hwnd, EM_SETEVENTMASK, 0, static_cast<LPARAM>(prev_mask & ~(ENM_CHANGE | ENM_SELCHANGE)));

		if (restore_sel) {
			::SendMessage(hwnd, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&saved_sel));
			::SendMessage(hwnd, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&saved_scroll));
		}

		if (ctrl.text_doc) {
			if (SUCCEEDED(ctrl.text_doc->Undo(tomSuspend, nullptr)))
				suspended_undo = true;
			if (SUCCEEDED(ctrl.text_doc->Freeze(&freeze_count)))
				frozen = true;
		}
		active = true;
	}

	~RichEditBatchGuard() {
		if (--ctrl.batch_depth != 0)
			return;

		if (active && hwnd) {
			if (restore_sel) {
				::SendMessage(hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&saved_sel));
				::SendMessage(hwnd, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&saved_scroll));
			}
			if (frozen && ctrl.text_doc)
				ctrl.text_doc->Unfreeze(&freeze_count);
			if (suspended_undo && ctrl.text_doc)
				ctrl.text_doc->Undo(tomResume, nullptr);
			::SendMessage(hwnd, EM_SETEVENTMASK, 0, static_cast<LPARAM>(prev_mask));
		}
		ctrl.suppress_text_events = prev_suppress_text;
		ctrl.suppress_selection_events = prev_suppress_sel;
	}
};

SubsTextEditCtrl::SubsTextEditCtrl(wxWindow* parent, wxSize wsize, long style, agi::Context *context)
: wxTextCtrl(parent, wxID_ANY, wxEmptyString, wxDefaultPosition, wsize,
	style | wxTE_MULTILINE | wxTE_RICH2 | wxTE_NOHIDESEL)
, spellchecker(SpellCheckerFactory::GetSpellChecker())
, thesaurus(std::make_unique<Thesaurus>())
, context(context)
, style_cache(std::make_unique<StyleCache>())
{
	HWND hwnd = static_cast<HWND>(GetHandle());
	if (hwnd) {
		// Ensure selection change notifications are delivered alongside ENM_CHANGE.
		DWORD mask = static_cast<DWORD>(::SendMessage(hwnd, EM_GETEVENTMASK, 0, 0));
		::SendMessage(hwnd, EM_SETEVENTMASK, 0, static_cast<LPARAM>(mask | ENM_CHANGE | ENM_SELCHANGE));

		// Enable BiDi editing on all Windows locales (not only RTL system locales).
		::SendMessage(hwnd, EM_SETEDITSTYLE, SES_BIDI, SES_BIDI);
		BIDIOPTIONS bo{};
		bo.cbSize = sizeof(bo);
#if defined(_RICHEDIT_VER) && (_RICHEDIT_VER >= 0x0600)
		bo.wMask = BOM_UNICODEBIDI;
		bo.wEffects = BOE_UNICODEBIDI;
		::SendMessage(hwnd, EM_SETBIDIOPTIONS, 0, reinterpret_cast<LPARAM>(&bo));
#endif

		// Acquire ITextDocument for flicker-free Freeze/Unfreeze and Undo suspension.
		// Use __uuidof(ITextDocument) so we do not depend on an exported IID_ITextDocument symbol.
		IRichEditOle *ole = nullptr;
		if (::SendMessage(hwnd, EM_GETOLEINTERFACE, 0, reinterpret_cast<LPARAM>(&ole)) && ole) {
			ole->QueryInterface(__uuidof(ITextDocument), reinterpret_cast<void**>(&text_doc));
			ole->Release();
		}
	}

	calltip_popup = new SubsCallTipPopup(this);
	text_direction = agi::TextDirectionFromString(OPT_GET("Subtitle/Edit Box/Text Direction")->GetString());

	SetStyles();
	ApplyParagraphDirection(true);

	using std::bind;

	Bind(wxEVT_TEXT, &SubsTextEditCtrl::OnTextChanged, this);
	Bind(wxEVT_CHAR_HOOK, &SubsTextEditCtrl::OnKeyDown, this);
	Bind(wxEVT_KILL_FOCUS, &SubsTextEditCtrl::OnLoseFocus, this);
	Bind(wxEVT_RIGHT_DOWN, &SubsTextEditCtrl::OnRightDown, this);
	Bind(wxEVT_CONTEXT_MENU, &SubsTextEditCtrl::OnContextMenu, this);
	Bind(wxEVT_LEFT_DCLICK, &SubsTextEditCtrl::OnLeftDClick, this);
	Bind(wxEVT_IDLE, [this](wxIdleEvent&) { UpdateCallTip(); });

	Bind(wxEVT_MENU, bind(&cmd::call, "edit/comment", context), EDIT_MENU_COMMENT);
	Bind(wxEVT_MENU, bind(&SubsTextEditCtrl::Cut, this), EDIT_MENU_CUT);
	Bind(wxEVT_MENU, bind(&SubsTextEditCtrl::Copy, this), EDIT_MENU_COPY);
	Bind(wxEVT_MENU, bind(&SubsTextEditCtrl::Paste, this), EDIT_MENU_PASTE);
	Bind(wxEVT_MENU, bind(&SubsTextEditCtrl::SelectAll, this), EDIT_MENU_SELECT_ALL);

	Bind(wxEVT_MENU, [this](wxCommandEvent&) { SetTextDirection(agi::TextDirection::Auto, true); }, EDIT_MENU_DIR_AUTO);
	Bind(wxEVT_MENU, [this](wxCommandEvent&) { SetTextDirection(agi::TextDirection::LTR, true); }, EDIT_MENU_DIR_LTR);
	Bind(wxEVT_MENU, [this](wxCommandEvent&) { SetTextDirection(agi::TextDirection::RTL, true); }, EDIT_MENU_DIR_RTL);

	if (context) {
		Bind(wxEVT_MENU, bind(&cmd::call, "edit/line/split/preserve", context), EDIT_MENU_SPLIT_PRESERVE);
		Bind(wxEVT_MENU, bind(&cmd::call, "edit/line/split/estimate", context), EDIT_MENU_SPLIT_ESTIMATE);
		Bind(wxEVT_MENU, bind(&cmd::call, "edit/line/split/video", context), EDIT_MENU_SPLIT_VIDEO);
	}

	Bind(wxEVT_MENU, [this](wxCommandEvent&) {
		if (spellchecker) spellchecker->AddWord(currentWord);
		UpdateStyle();
		SetFocus();
	}, EDIT_MENU_ADD_TO_DICT);

	Bind(wxEVT_MENU, [this](wxCommandEvent&) {
		if (spellchecker) spellchecker->RemoveWord(currentWord);
		UpdateStyle();
		SetFocus();
	}, EDIT_MENU_REMOVE_FROM_DICT);

	Bind(wxEVT_MENU, &SubsTextEditCtrl::OnUseSuggestion, this, EDIT_MENU_SUGGESTIONS, EDIT_MENU_THESAURUS - 1);
	Bind(wxEVT_MENU, &SubsTextEditCtrl::OnUseSuggestion, this, EDIT_MENU_THESAURUS_SUGS, EDIT_MENU_DIC_LANGUAGE - 1);
	Bind(wxEVT_MENU, &SubsTextEditCtrl::OnSetDicLanguage, this, EDIT_MENU_DIC_LANGS, EDIT_MENU_THES_LANGUAGE - 1);
	Bind(wxEVT_MENU, &SubsTextEditCtrl::OnSetThesLanguage, this, EDIT_MENU_THES_LANGS, EDIT_MENU_THES_LANGS + LANGS_MAX);

	OPT_SUB("Subtitle/Edit Box/Font Face", &SubsTextEditCtrl::SetStyles, this);
	OPT_SUB("Subtitle/Edit Box/Font Size", &SubsTextEditCtrl::SetStyles, this);
	Subscribe("Normal");
	Subscribe("Comment");
	Subscribe("Drawing Command");
	Subscribe("Drawing X");
	Subscribe("Drawing Y");
	OPT_SUB("Colour/Subtitle/Syntax/Underline/Drawing Endpoint", &SubsTextEditCtrl::SetStyles, this);
	Subscribe("Brackets");
	Subscribe("Slashes");
	Subscribe("Tags");
	Subscribe("Error");
	Subscribe("Parameters");
	Subscribe("Line Break");
	Subscribe("Karaoke Template");
	Subscribe("Karaoke Variable");

	OPT_SUB(app_theme::ColourOption("Subtitle/Background"), &SubsTextEditCtrl::SetStyles, this);
	OPT_SUB("Subtitle/Highlight/Syntax", &SubsTextEditCtrl::UpdateStyle, this);
	OPT_SUB("App/Call Tips", &SubsTextEditCtrl::UpdateCallTip, this);
	OPT_SUB("Subtitle/Edit Box/Text Direction", [this] {
		auto dir = agi::TextDirectionFromString(OPT_GET("Subtitle/Edit Box/Text Direction")->GetString());
		if (dir != text_direction) {
			text_direction = dir;
			ApplyParagraphDirection(true);
			EmitDirectionChanged();
		}
	});
}

SubsTextEditCtrl::~SubsTextEditCtrl() {
	CancelCallTip();
	if (text_doc) {
		text_doc->Release();
		text_doc = nullptr;
	}
}

void SubsTextEditCtrl::Subscribe(std::string const& name) {
	OPT_SUB(app_theme::ColourOption("Subtitle/Syntax/" + name), &SubsTextEditCtrl::SetStyles, this);
	OPT_SUB(app_theme::ColourOption("Subtitle/Syntax/Background/" + name), &SubsTextEditCtrl::SetStyles, this);
	OPT_SUB("Colour/Subtitle/Syntax/Bold/" + name, &SubsTextEditCtrl::SetStyles, this);
}

void SubsTextEditCtrl::OnLoseFocus(wxFocusEvent &event) {
	CancelCallTip();
	event.Skip();
}

void SubsTextEditCtrl::CancelCallTip() {
	if (calltip_popup && calltip_popup->IsShown())
		calltip_popup->Hide();
}

void SubsTextEditCtrl::EmitTextChanged(bool start_action) {
	wxCommandEvent evt(EVT_SUBS_TEXT_CHANGED, GetId());
	evt.SetEventObject(this);
	evt.SetInt(start_action ? 1 : 0);
	ProcessWindowEvent(evt);
}

void SubsTextEditCtrl::EmitSelectionChanged() {
	wxCommandEvent evt(EVT_SUBS_SELECTION_CHANGED, GetId());
	evt.SetEventObject(this);
	ProcessWindowEvent(evt);
}

void SubsTextEditCtrl::EmitDirectionChanged() {
	wxCommandEvent evt(EVT_SUBS_DIRECTION_CHANGED, GetId());
	evt.SetEventObject(this);
	evt.SetInt(static_cast<int>(text_direction));
	ProcessWindowEvent(evt);
}

bool SubsTextEditCtrl::MSWOnNotify(int idCtrl, WXLPARAM lParam, WXLPARAM *result) {
	const NMHDR *hdr = reinterpret_cast<const NMHDR*>(lParam);
	if (hdr && hdr->code == EN_SELCHANGE) {
		if (!suppress_selection_events && !in_style_update) {
			EmitSelectionChanged();
			UpdateCallTip();
		}
		return true;
	}
	return wxTextCtrl::MSWOnNotify(idCtrl, lParam, result);
}

bool SubsTextEditCtrl::MSWHandleMessage(WXLRESULT *result, WXUINT message, WXWPARAM wParam, WXLPARAM lParam) {
	switch (message) {
		case WM_PASTE:
			Paste();
			if (result) *result = 0;
			return true;

		case WM_KEYDOWN:
		case WM_SYSKEYDOWN: {
			const bool ctrl_down = (::GetKeyState(VK_CONTROL) & 0x8000) != 0;
			const bool shift_down = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
			const bool alt_down = (::GetKeyState(VK_MENU) & 0x8000) != 0;
			if (wParam == VK_SHIFT && ctrl_down && !alt_down) {
				const UINT vk = ::MapVirtualKey((static_cast<UINT>(lParam) >> 16) & 0xFF, MAPVK_VSC_TO_VK_EX);
				if (vk == VK_RSHIFT)
					pending_dir_switch = PendingDirSwitch::RTL;
				else if (vk == VK_LSHIFT)
					pending_dir_switch = PendingDirSwitch::LTR;
			}
			else if (wParam == VK_CONTROL && shift_down && !alt_down) {
				pending_dir_switch = ((::GetKeyState(VK_RSHIFT) & 0x8000) != 0)
					? PendingDirSwitch::RTL
					: PendingDirSwitch::LTR;
			}
			else if (wParam != VK_SHIFT && wParam != VK_CONTROL) {
				pending_dir_switch = PendingDirSwitch::None;
			}
			break;
		}

		case WM_KEYUP:
			if ((wParam == VK_SHIFT || wParam == VK_CONTROL) && pending_dir_switch != PendingDirSwitch::None) {
				const PendingDirSwitch sw = pending_dir_switch;
				pending_dir_switch = PendingDirSwitch::None;
				SetTextDirection(sw == PendingDirSwitch::RTL ? agi::TextDirection::RTL : agi::TextDirection::LTR, true);
				if (result) *result = 0;
				return true;
			}
			break;

		case WM_KILLFOCUS:
		case WM_LBUTTONDOWN:
		case WM_RBUTTONDOWN:
			pending_dir_switch = PendingDirSwitch::None;
			break;
	}
	return wxTextCtrl::MSWHandleMessage(result, message, wParam, lParam);
}

void SubsTextEditCtrl::OnKeyDown(wxKeyEvent &event) {
	if (event.GetKeyCode() == WXK_TAB) {
		Navigate(event.ShiftDown() ? wxNavigationKeyEvent::IsBackward : wxNavigationKeyEvent::IsForward);
		return;
	}

	if (event.GetKeyCode() == WXK_RETURN || event.GetKeyCode() == WXK_NUMPAD_ENTER) {
		if (event.GetModifiers() == wxMOD_SHIFT) {
			if (shift_enter_newline) {
				event.Skip();
				return;
			}
			const int sel_start = GetUtf8SelectionStart();
			const int sel_end = GetUtf8SelectionEnd();
			const char *brk = OPT_GET("Subtitle/Edit Box/Soft Line Break")->GetBool() ? "\\n" : "\\N";
			ReplaceUtf8Range(sel_start, sel_end, brk, false, true);
			return;
		}
		if (event.GetModifiers() == wxMOD_NONE || event.GetModifiers() == wxMOD_CONTROL) {
			// Consume bare Enter / Ctrl+Enter so RichEdit never inserts a literal CR.
			// SubsEditBox's wxEVT_CHAR_HOOK runs earlier (LIFO) so hotkeys still fire.
			return;
		}
	}

	event.Skip();
}

void SubsTextEditCtrl::SetStyles() {
	wxFont font = *wxNORMAL_FONT;
	font.SetEncoding(wxFONTENCODING_DEFAULT);
	wxString fontname = FontFace("Subtitle/Edit Box");
	if (!fontname.empty()) font.SetFaceName(fontname);
	font.SetPointSize(OPT_GET("Subtitle/Edit Box/Font Size")->GetInt());

	const wxColour default_background = app_theme::Colour("Subtitle/Background");
	const wxColour normal_fg = app_theme::Colour("Subtitle/Syntax/Normal");
	const bool underline_endpoint = OPT_GET("Colour/Subtitle/Syntax/Underline/Drawing Endpoint")->GetBool();

	auto load_style = [&](int id, std::string const& name, bool underline = false) {
		const wxColour fg = app_theme::Colour("Subtitle/Syntax/" + name);
		const agi::OptionValue *bg_opt = OPT_GET(app_theme::ColourOption("Subtitle/Syntax/Background/" + name));
		const wxColour bg = (bg_opt && bg_opt->GetType() == agi::OptionType::Color)
			? to_wx(bg_opt->GetColor())
			: default_background;
		const bool bold = OPT_GET("Colour/Subtitle/Syntax/Bold/" + name)->GetBool();
		style_cache->formats[id] = MakeBaseCharFormat(font, fg, bg, bold, underline);
	};

	namespace ss = agi::ass::SyntaxStyle;
	load_style(ss::NORMAL, "Normal");
	load_style(ss::COMMENT, "Comment");
	load_style(ss::DRAWING_CMD, "Drawing Command");
	load_style(ss::DRAWING_X, "Drawing X");
	load_style(ss::DRAWING_Y, "Drawing Y");
	load_style(ss::DRAWING_ENDPOINT_X, "Drawing X", underline_endpoint);
	load_style(ss::DRAWING_ENDPOINT_Y, "Drawing Y", underline_endpoint);
	load_style(ss::OVERRIDE, "Brackets");
	load_style(ss::PUNCTUATION, "Slashes");
	load_style(ss::TAG, "Tags");
	load_style(ss::ERROR, "Error");
	load_style(ss::PARAMETER, "Parameters");
	load_style(ss::LINE_BREAK, "Line Break");
	load_style(ss::KARAOKE_TEMPLATE, "Karaoke Template");
	load_style(ss::KARAOKE_VARIABLE, "Karaoke Variable");

	CHARFORMAT2W spell_cf = style_cache->formats[ss::NORMAL];
	spell_cf.dwEffects |= CFE_UNDERLINE;
#if defined(_RICHEDIT_VER) && (_RICHEDIT_VER >= 0x0800)
	spell_cf.bUnderlineType = CFU_UNDERLINEWAVE;
	spell_cf.bUnderlineColor = kRichEditRedUnderlineIndex;
#else
	spell_cf.bUnderlineType = static_cast<BYTE>(CFU_UNDERLINEWAVE | (kRichEditRedUnderlineIndex << 4));
#endif
	style_cache->spelling_format = spell_cf;

	{
		RichEditBatchGuard guard(*this, true);
		SetBackgroundColour(default_background);
		SetForegroundColour(normal_fg);
		SetFont(font);

		HWND hwnd = static_cast<HWND>(GetHandle());
		if (hwnd) {
			::SendMessage(hwnd, EM_SETCHARFORMAT, SCF_DEFAULT,
				reinterpret_cast<LPARAM>(&style_cache->formats[ss::NORMAL]));
		}
	}

	UpdateStyle();
}

void SubsTextEditCtrl::UpdateStyle() {
	if (in_style_update) return;
	in_style_update = true;

	AssDialogue *diag = context ? context->selectionController->GetActiveLine() : nullptr;
	const bool template_line = diag && diag->Comment &&
		(boost::istarts_with(diag->Effect.get(), "template") || boost::istarts_with(diag->Effect.get(), "mixin"));

	tokenized_line = agi::ass::TokenizeDialogueBody(line_text, template_line);
	agi::ass::SplitWords(line_text, tokenized_line);
	offset_map.SetText(line_text);

	cursor_pos = -1;

	HWND hwnd = static_cast<HWND>(GetHandle());
	if (hwnd) {
		RichEditBatchGuard guard(*this, true);

		namespace ss = agi::ass::SyntaxStyle;
		CHARRANGE all{0, -1};
		::SendMessage(hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&all));
		::SendMessage(hwnd, EM_SETCHARFORMAT, SCF_SELECTION,
			reinterpret_cast<LPARAM>(&style_cache->formats[ss::NORMAL]));

		if (OPT_GET("Subtitle/Highlight/Syntax")->GetBool() && !line_text.empty()) {
			size_t pos = 0;
			for (auto const& style_range : agi::ass::SyntaxHighlight(line_text, tokenized_line, spellchecker.get())) {
				if (style_range.type != ss::NORMAL && style_range.length > 0) {
					auto [u16_start, u16_end] = offset_map.Utf8RangeToUtf16(pos, pos + style_range.length);
					if (u16_end > u16_start) {
						CHARRANGE cr{static_cast<LONG>(u16_start), static_cast<LONG>(u16_end)};
						::SendMessage(hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&cr));

						const CHARFORMAT2W *cf = nullptr;
						if (style_range.type == ss::SPELLING)
							cf = &style_cache->spelling_format;
						else if (style_range.type >= 0 && static_cast<size_t>(style_range.type) < style_cache->formats.size())
							cf = &style_cache->formats[style_range.type];

						if (cf) {
							::SendMessage(hwnd, EM_SETCHARFORMAT, SCF_SELECTION,
								reinterpret_cast<LPARAM>(cf));
						}
					}
				}
				pos += style_range.length;
			}
		}

		if (text_direction == agi::TextDirection::Auto)
			ApplyParagraphDirection(false);
	}

	in_style_update = false;
	UpdateCallTip();
}

void SubsTextEditCtrl::ApplyParagraphDirection(bool force) {
	const bool want_rtl = (text_direction == agi::TextDirection::RTL) ||
		(text_direction == agi::TextDirection::Auto && agi::DetectAssTextIsRtl(line_text));

	if (!force && has_applied_direction && want_rtl == effective_rtl)
		return;

	effective_rtl = want_rtl;
	has_applied_direction = true;

	HWND hwnd = static_cast<HWND>(GetHandle());
	if (!hwnd) return;

	RichEditBatchGuard guard(*this, true);

	CHARRANGE all{0, -1};
	::SendMessage(hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&all));

	PARAFORMAT2 pf{};
	pf.cbSize = sizeof(pf);
	pf.dwMask = PFM_RTLPARA | PFM_ALIGNMENT;
	pf.wEffects = effective_rtl ? PFE_RTLPARA : 0;
	pf.wAlignment = effective_rtl ? PFA_RIGHT : PFA_LEFT;
	::SendMessage(hwnd, EM_SETPARAFORMAT, 0, reinterpret_cast<LPARAM>(&pf));

#if defined(_RICHEDIT_VER) && (_RICHEDIT_VER >= 0x0800)
	BIDIOPTIONS bo{};
	bo.cbSize = sizeof(bo);
	bo.wMask = BOM_UNICODEBIDI;
	bo.wEffects = BOE_UNICODEBIDI | BOE_FORCERECALC;
	::SendMessage(hwnd, EM_SETBIDIOPTIONS, 0, reinterpret_cast<LPARAM>(&bo));
#endif
	Refresh();
}

void SubsTextEditCtrl::SetTextDirection(agi::TextDirection dir, bool save_option) {
	const bool changed = (text_direction != dir);
	text_direction = dir;
	if (save_option)
		OPT_SET("Subtitle/Edit Box/Text Direction")->SetString(agi::TextDirectionToString(dir));

	ApplyParagraphDirection(true);
	if (changed)
		EmitDirectionChanged();
}

void SubsTextEditCtrl::UpdateCallTip() {
	if (!calltip_popup) return;
	if (!OPT_GET("App/Call Tips")->GetBool()) {
		CancelCallTip();
		return;
	}

	const int pos = GetUtf8InsertionPoint();
	if (pos == cursor_pos) return;
	cursor_pos = pos;

	agi::Calltip new_calltip = agi::GetCalltip(tokenized_line, line_text, pos);
	if (!new_calltip.text) {
		CancelCallTip();
		return;
	}

	const bool tip_changed = !calltip_popup->IsShown() ||
		calltip_position != new_calltip.tag_position ||
		calltip_text != new_calltip.text;

	calltip_position = new_calltip.tag_position;
	calltip_text = new_calltip.text;

	calltip_popup->SetTip(calltip_text, new_calltip.highlight_start, new_calltip.highlight_end);

	if (tip_changed) {
		HWND hwnd = static_cast<HWND>(GetHandle());
		if (!hwnd) return;
		const size_t u16_pos = offset_map.Utf8ToUtf16(new_calltip.tag_position);
		POINTL pt{0, 0};
		if (::SendMessage(hwnd, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&pt), static_cast<LPARAM>(u16_pos)) == -1) {
			pt.x = 0;
			pt.y = 0;
		}
		wxPoint screen_pt = ClientToScreen(wxPoint(pt.x, pt.y + GetCharHeight() + FromDIP(2)));

		const int disp_idx = wxDisplay::GetFromWindow(this);
		if (disp_idx != wxNOT_FOUND) {
			const wxRect area = wxDisplay(disp_idx).GetClientArea();
			const wxSize popup_sz = calltip_popup->GetSize();
			if (screen_pt.x + popup_sz.GetWidth() > area.GetRight())
				screen_pt.x = std::max(area.GetLeft(), area.GetRight() - popup_sz.GetWidth());
			if (screen_pt.x < area.GetLeft())
				screen_pt.x = area.GetLeft();
			if (screen_pt.y + popup_sz.GetHeight() > area.GetBottom())
				screen_pt.y = std::max(area.GetTop(), ClientToScreen(wxPoint(pt.x, pt.y)).y - popup_sz.GetHeight() - FromDIP(2));
		}

		calltip_popup->Move(screen_pt);
		calltip_popup->Show();
	}
}

void SubsTextEditCtrl::ReplaceAllAndSync(std::string const& new_text, int sel_start, int sel_end, bool emit_change, bool force_new_undo) {
	{
		RichEditBatchGuard guard(*this, false);
		line_text = new_text;
		offset_map.SetText(line_text);
		ChangeValue(to_wx(line_text));
		last_edit_kind = EditKind::None;
		last_edit_utf8_pos = -1;
		UpdateStyle();
		ApplyParagraphDirection(true);

		HWND hwnd = static_cast<HWND>(GetHandle());
		if (hwnd) {
			const int max_len = static_cast<int>(line_text.size());
			const int clamped_s = std::clamp(sel_start, 0, max_len);
			const int clamped_e = std::clamp(sel_end, 0, max_len);
			auto [u16_s, u16_e] = offset_map.Utf8RangeToUtf16(clamped_s, clamped_e);
			CHARRANGE cr{static_cast<LONG>(std::min(u16_s, u16_e)), static_cast<LONG>(std::max(u16_s, u16_e))};
			::SendMessage(hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&cr));
		}
	}

	if (emit_change)
		EmitTextChanged(force_new_undo);
	EmitSelectionChanged();
	UpdateCallTip();
}

void SubsTextEditCtrl::ReplaceUtf8Range(int start, int end, std::string_view replacement, bool select_inserted, bool force_new_undo) {
	const int max_len = static_cast<int>(line_text.size());
	const int lo = std::clamp(std::min(start, end), 0, max_len);
	const int hi = std::clamp(std::max(start, end), 0, max_len);

	std::string new_text = line_text;
	new_text.replace(static_cast<size_t>(lo), static_cast<size_t>(hi - lo), replacement.data(), replacement.size());

	const int ins_end = lo + static_cast<int>(replacement.size());
	const int sel_s = select_inserted ? lo : ins_end;
	ReplaceAllAndSync(new_text, sel_s, ins_end, true, force_new_undo);
}

void SubsTextEditCtrl::SetTextTo(std::string const& text) {
	const int insertion_point = GetUtf8InsertionPoint();
	const int clamped_ip = std::clamp(insertion_point, 0, static_cast<int>(line_text.size()));
	const auto old_pos = agi::CharacterCount(std::string_view(line_text).substr(0, clamped_ip), 0);

	Freeze();
	{
		RichEditBatchGuard guard(*this, false);
		line_text = text;
		offset_map.SetText(line_text);
		ChangeValue(to_wx(line_text));
		EmptyUndoBuffer();
		last_edit_kind = EditKind::None;
		last_edit_utf8_pos = -1;
		UpdateStyle();
		ApplyParagraphDirection(true);
	}
	Thaw();

	const int pos = static_cast<int>(agi::IndexOfCharacter(text, old_pos));
	if (context) {
		context->textSelectionController->SetSelection(pos, pos);
	}
	else {
		SetUtf8Selection(pos, pos);
	}
	UpdateCallTip();
}

void SubsTextEditCtrl::OnTextChanged(wxCommandEvent&) {
	if (suppress_text_events || in_style_update)
		return;

	std::string new_text = GetTextUtf8();
	if (new_text == line_text)
		return;

	const size_t old_len = line_text.size();
	const size_t new_len = new_text.size();

	line_text = std::move(new_text);
	offset_map.SetText(line_text);

	const int caret = GetUtf8InsertionPoint();
	bool start_action = true;
	if (new_len > old_len) {
		const int delta = static_cast<int>(new_len - old_len);
		if (last_edit_kind == EditKind::Insert && caret == last_edit_utf8_pos + delta)
			start_action = false;
		last_edit_kind = EditKind::Insert;
	}
	else if (new_len < old_len) {
		const int delta = static_cast<int>(old_len - new_len);
		if (last_edit_kind == EditKind::Delete && caret == last_edit_utf8_pos - delta)
			start_action = false;
		last_edit_kind = EditKind::Delete;
	}
	else {
		last_edit_kind = EditKind::None;
	}
	last_edit_utf8_pos = caret;

	UpdateStyle();
	EmitTextChanged(start_action);
	EmitSelectionChanged();
}

std::string SubsTextEditCtrl::GetTextUtf8() const {
	return from_wx(GetValue());
}

void SubsTextEditCtrl::ClearText() {
	ReplaceAllAndSync("", 0, 0, false, true);
}

void SubsTextEditCtrl::SetShiftEnterNewline(bool allow) {
	shift_enter_newline = allow;
}

void SubsTextEditCtrl::InsertTextUtf8(std::string_view text) {
	ReplaceUtf8Range(GetUtf8SelectionStart(), GetUtf8SelectionEnd(), text, false, true);
}

int SubsTextEditCtrl::GetUtf8InsertionPoint() const {
	HWND hwnd = static_cast<HWND>(GetHandle());
	if (!hwnd) return 0;
	CHARRANGE cr{0, 0};
	::SendMessage(hwnd, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&cr));
	return static_cast<int>(offset_map.Utf16ToUtf8(static_cast<size_t>(std::max<LONG>(0, cr.cpMax))));
}

int SubsTextEditCtrl::GetUtf8SelectionStart() const {
	HWND hwnd = static_cast<HWND>(GetHandle());
	if (!hwnd) return 0;
	CHARRANGE cr{0, 0};
	::SendMessage(hwnd, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&cr));
	return static_cast<int>(offset_map.Utf16ToUtf8(static_cast<size_t>(std::max<LONG>(0, cr.cpMin))));
}

int SubsTextEditCtrl::GetUtf8SelectionEnd() const {
	HWND hwnd = static_cast<HWND>(GetHandle());
	if (!hwnd) return 0;
	CHARRANGE cr{0, 0};
	::SendMessage(hwnd, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&cr));
	return static_cast<int>(offset_map.Utf16ToUtf8(static_cast<size_t>(std::max<LONG>(0, cr.cpMax))));
}

void SubsTextEditCtrl::SetUtf8InsertionPoint(int pos) {
	SetUtf8Selection(pos, pos);
}

void SubsTextEditCtrl::SetUtf8Selection(int start, int end) {
	HWND hwnd = static_cast<HWND>(GetHandle());
	if (!hwnd) return;
	const int max_len = static_cast<int>(line_text.size());
	const int cs = std::clamp(start, 0, max_len);
	const int ce = std::clamp(end, 0, max_len);
	auto [u16_s, u16_e] = offset_map.Utf8RangeToUtf16(cs, ce);
	CHARRANGE cr{static_cast<LONG>(std::min(u16_s, u16_e)), static_cast<LONG>(std::max(u16_s, u16_e))};
	::SendMessage(hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&cr));
}

bool SubsTextEditCtrl::HasEditorFocus() const {
	return HasFocus();
}

void SubsTextEditCtrl::Paste() {
	std::string data = GetClipboard();
	boost::replace_all(data, "\r\n", "\\N");
	boost::replace_all(data, "\n", "\\N");
	boost::replace_all(data, "\r", "\\N");

	ReplaceUtf8Range(GetUtf8SelectionStart(), GetUtf8SelectionEnd(), data, false, true);
}

int SubsTextEditCtrl::PositionFromClientPoint(wxPoint pt) const {
	HWND hwnd = static_cast<HWND>(GetHandle());
	if (!hwnd) return -1;
	POINTL ptl{pt.x, pt.y};
	LRESULT u16_pos = ::SendMessage(hwnd, EM_CHARFROMPOS, 0, reinterpret_cast<LPARAM>(&ptl));
	if (u16_pos < 0) return -1;
	return static_cast<int>(offset_map.Utf16ToUtf8(static_cast<size_t>(u16_pos)));
}

void SubsTextEditCtrl::OnRightDown(wxMouseEvent &event) {
	right_click_pending = true;
	right_click_anchor = GetUtf8SelectionStart();
	right_click_caret = GetUtf8SelectionEnd();
	right_click_position = PositionFromClientPoint(event.GetPosition());
	// Do not pass the click to RichEdit: its native handler can move the caret or
	// discard the selection before WM_CONTEXTMENU opens our popup menu.
}

void SubsTextEditCtrl::OnLeftDClick(wxMouseEvent &event) {
	const int utf8_pos = PositionFromClientPoint(event.GetPosition());
	if (utf8_pos >= 0) {
		auto bounds = GetBoundsOfWordAtPosition(utf8_pos);
		if (bounds.second != 0) {
			SetUtf8Selection(bounds.first, bounds.first + bounds.second);
			EmitSelectionChanged();
			return;
		}
	}
	event.Skip();
}

void SubsTextEditCtrl::OnContextMenu(wxContextMenuEvent &event) {
	const wxPoint pos = event.GetPosition();
	int activePos;
	if (right_click_pending) {
		activePos = right_click_position;
		SetUtf8Selection(right_click_anchor, right_click_caret);
		right_click_pending = false;
	}
	else if (pos == wxDefaultPosition)
		activePos = GetUtf8InsertionPoint();
	else
		activePos = PositionFromClientPoint(ScreenToClient(pos));
	if (activePos < 0) activePos = GetUtf8InsertionPoint();

	currentWordPos = GetBoundsOfWordAtPosition(activePos);
	currentWord = line_text.substr(currentWordPos.first, currentWordPos.second);

	wxMenu menu;

	cmd::Command *comment = cmd::get("edit/comment");
	menu.Append(EDIT_MENU_COMMENT, comment->StrMenu(context));
	menu.AppendSeparator();

	if (spellchecker) {
		AddSpellCheckerEntries(menu);

		menu.Append(-1, _("Spell checker language"), GetLanguagesMenu(
			EDIT_MENU_DIC_LANGS,
			to_wx(OPT_GET("Tool/Spell Checker/Language")->GetString()),
			to_wx(spellchecker->GetLanguageList())));
		menu.AppendSeparator();
	}

	AddThesaurusEntries(menu);

	// Standard actions
	const bool has_selection = GetUtf8SelectionStart() != GetUtf8SelectionEnd();
	menu.Append(EDIT_MENU_CUT, _("Cu&t"))->Enable(has_selection);
	menu.Append(EDIT_MENU_COPY, _("&Copy"))->Enable(has_selection);
	menu.Append(EDIT_MENU_PASTE, _("&Paste"))->Enable(CanPaste());
	menu.AppendSeparator();
	menu.Append(EDIT_MENU_SELECT_ALL, _("Select &All"));
	menu.AppendSeparator();

	AddDirectionEntries(menu);

	// Split
	if (context) {
		menu.AppendSeparator();
		menu.Append(EDIT_MENU_SPLIT_PRESERVE, _("Split at cursor (preserve times)"));
		menu.Append(EDIT_MENU_SPLIT_ESTIMATE, _("Split at cursor (estimate times)"));
		cmd::Command *split_video = cmd::get("edit/line/split/video");
		menu.Append(EDIT_MENU_SPLIT_VIDEO, split_video->StrMenu(context))->Enable(split_video->Validate(context));
	}

	PopupMenu(&menu);
}

#else // !__WXMSW__

// TODO: Implement native GtkTextView (__WXGTK__) and NSTextView (__WXMAC__) RTL backends.
//       Until then, keep the existing wxStyledTextCtrl implementation active.

SubsTextEditCtrl::SubsTextEditCtrl(wxWindow* parent, wxSize wsize, long style, agi::Context *context)
: wxStyledTextCtrl(parent, -1, wxDefaultPosition, wsize, style)
, spellchecker(SpellCheckerFactory::GetSpellChecker())
, thesaurus(std::make_unique<Thesaurus>())
, context(context)
{
	SetWrapMode(wxSTC_WRAP_WORD);
	SetMarginWidth(1, 0);
	UsePopUp(wxSTC_POPUP_NEVER);
	SetStyles();
	SetModEventMask(wxSTC_MOD_INSERTTEXT | wxSTC_MOD_DELETETEXT | wxSTC_STARTACTION);

	// Set hotkeys
	CmdKeyClear(wxSTC_KEY_RETURN, wxSTC_KEYMOD_CTRL);
	CmdKeyClear(wxSTC_KEY_RETURN, wxSTC_KEYMOD_SHIFT);
	CmdKeyClear(wxSTC_KEY_RETURN, wxSTC_KEYMOD_NORM);
	CmdKeyClear(wxSTC_KEY_TAB, wxSTC_KEYMOD_NORM);
	CmdKeyClear(wxSTC_KEY_TAB, wxSTC_KEYMOD_SHIFT);
	CmdKeyClear('D', wxSTC_KEYMOD_CTRL);
	CmdKeyClear('L', wxSTC_KEYMOD_CTRL);
	CmdKeyClear('L', wxSTC_KEYMOD_CTRL | wxSTC_KEYMOD_SHIFT);
	CmdKeyClear('T', wxSTC_KEYMOD_CTRL);
	CmdKeyClear('T', wxSTC_KEYMOD_CTRL | wxSTC_KEYMOD_SHIFT);
	CmdKeyClear('U', wxSTC_KEYMOD_CTRL);

	text_direction = agi::TextDirectionFromString(OPT_GET("Subtitle/Edit Box/Text Direction")->GetString());

	using std::bind;

	Bind(wxEVT_CHAR_HOOK, &SubsTextEditCtrl::OnKeyDown, this);
	Bind(wxEVT_KILL_FOCUS, &SubsTextEditCtrl::OnLoseFocus, this);

	Bind(wxEVT_MENU, bind(&cmd::call, "edit/comment", context), EDIT_MENU_COMMENT);
	Bind(wxEVT_MENU, bind(&SubsTextEditCtrl::Cut, this), EDIT_MENU_CUT);
	Bind(wxEVT_MENU, bind(&SubsTextEditCtrl::Copy, this), EDIT_MENU_COPY);
	Bind(wxEVT_MENU, bind(&SubsTextEditCtrl::Paste, this), EDIT_MENU_PASTE);
	Bind(wxEVT_MENU, bind(&SubsTextEditCtrl::SelectAll, this), EDIT_MENU_SELECT_ALL);

	Bind(wxEVT_MENU, [this](wxCommandEvent&) { SetTextDirection(agi::TextDirection::Auto, true); }, EDIT_MENU_DIR_AUTO);
	Bind(wxEVT_MENU, [this](wxCommandEvent&) { SetTextDirection(agi::TextDirection::LTR, true); }, EDIT_MENU_DIR_LTR);
	Bind(wxEVT_MENU, [this](wxCommandEvent&) { SetTextDirection(agi::TextDirection::RTL, true); }, EDIT_MENU_DIR_RTL);

	if (context) {
		Bind(wxEVT_MENU, bind(&cmd::call, "edit/line/split/preserve", context), EDIT_MENU_SPLIT_PRESERVE);
		Bind(wxEVT_MENU, bind(&cmd::call, "edit/line/split/estimate", context), EDIT_MENU_SPLIT_ESTIMATE);
		Bind(wxEVT_MENU, bind(&cmd::call, "edit/line/split/video", context), EDIT_MENU_SPLIT_VIDEO);
	}

	Bind(wxEVT_CONTEXT_MENU, &SubsTextEditCtrl::OnContextMenu, this);
	Bind(wxEVT_RIGHT_DOWN, &SubsTextEditCtrl::OnRightDown, this);
	Bind(wxEVT_IDLE, std::bind(&SubsTextEditCtrl::UpdateCallTip, this));
	Bind(wxEVT_STC_DOUBLECLICK, &SubsTextEditCtrl::OnDoubleClick, this);
	Bind(wxEVT_STC_MODIFIED, &SubsTextEditCtrl::OnStcModified, this);
	Bind(wxEVT_STC_UPDATEUI, &SubsTextEditCtrl::OnStcUpdateUI, this);
	Bind(wxEVT_STC_STYLENEEDED, [this](wxStyledTextEvent&) {
		{
			std::string text = GetTextRaw().data();
			if (text == line_text) return;
			line_text = std::move(text);
		}

		UpdateStyle();
	});

	OPT_SUB("Subtitle/Edit Box/Font Face", &SubsTextEditCtrl::SetStyles, this);
	OPT_SUB("Subtitle/Edit Box/Font Size", &SubsTextEditCtrl::SetStyles, this);
	Subscribe("Normal");
	Subscribe("Comment");
	Subscribe("Drawing Command");
	Subscribe("Drawing X");
	Subscribe("Drawing Y");
	OPT_SUB("Colour/Subtitle/Syntax/Underline/Drawing Endpoint", &SubsTextEditCtrl::SetStyles, this);
	Subscribe("Brackets");
	Subscribe("Slashes");
	Subscribe("Tags");
	Subscribe("Error");
	Subscribe("Parameters");
	Subscribe("Line Break");
	Subscribe("Karaoke Template");
	Subscribe("Karaoke Variable");

	OPT_SUB(app_theme::ColourOption("Subtitle/Background"), &SubsTextEditCtrl::SetStyles, this);
	OPT_SUB("Subtitle/Highlight/Syntax", &SubsTextEditCtrl::UpdateStyle, this);
	OPT_SUB("App/Call Tips", &SubsTextEditCtrl::UpdateCallTip, this);

	Bind(wxEVT_MENU, [this](wxCommandEvent&) {
		if (spellchecker) spellchecker->AddWord(currentWord);
		UpdateStyle();
		SetFocus();
	}, EDIT_MENU_ADD_TO_DICT);

	Bind(wxEVT_MENU, [this](wxCommandEvent&) {
		if (spellchecker) spellchecker->RemoveWord(currentWord);
		UpdateStyle();
		SetFocus();
	}, EDIT_MENU_REMOVE_FROM_DICT);

	Bind(wxEVT_MENU, &SubsTextEditCtrl::OnUseSuggestion, this, EDIT_MENU_SUGGESTIONS, EDIT_MENU_THESAURUS - 1);
	Bind(wxEVT_MENU, &SubsTextEditCtrl::OnUseSuggestion, this, EDIT_MENU_THESAURUS_SUGS, EDIT_MENU_DIC_LANGUAGE - 1);
	Bind(wxEVT_MENU, &SubsTextEditCtrl::OnSetDicLanguage, this, EDIT_MENU_DIC_LANGS, EDIT_MENU_THES_LANGUAGE - 1);
	Bind(wxEVT_MENU, &SubsTextEditCtrl::OnSetThesLanguage, this, EDIT_MENU_THES_LANGS, EDIT_MENU_THES_LANGS + LANGS_MAX);
}

SubsTextEditCtrl::~SubsTextEditCtrl() {
}

void SubsTextEditCtrl::Subscribe(std::string const& name) {
	OPT_SUB(app_theme::ColourOption("Subtitle/Syntax/" + name), &SubsTextEditCtrl::SetStyles, this);
	OPT_SUB(app_theme::ColourOption("Subtitle/Syntax/Background/" + name), &SubsTextEditCtrl::SetStyles, this);
	OPT_SUB("Colour/Subtitle/Syntax/Bold/" + name, &SubsTextEditCtrl::SetStyles, this);
}

void SubsTextEditCtrl::OnStcModified(wxStyledTextEvent &event) {
	wxCommandEvent evt(EVT_SUBS_TEXT_CHANGED, GetId());
	evt.SetEventObject(this);
	evt.SetInt((event.GetModificationType() & wxSTC_STARTACTION) ? 1 : 0);
	ProcessWindowEvent(evt);
}

void SubsTextEditCtrl::OnStcUpdateUI(wxStyledTextEvent&) {
	wxCommandEvent evt(EVT_SUBS_SELECTION_CHANGED, GetId());
	evt.SetEventObject(this);
	ProcessWindowEvent(evt);
}

void SubsTextEditCtrl::OnLoseFocus(wxFocusEvent &event) {
	CallTipCancel();
	event.Skip();
}

void SubsTextEditCtrl::OnKeyDown(wxKeyEvent &event) {
	event.Skip();

	// Workaround for wxSTC eating tabs.
	if (event.GetKeyCode() == WXK_TAB)
		Navigate(event.ShiftDown() ? wxNavigationKeyEvent::IsBackward : wxNavigationKeyEvent::IsForward);
	else if (event.GetKeyCode() == WXK_RETURN && event.GetModifiers() == wxMOD_SHIFT && !shift_enter_newline) {
		auto sel_start = GetSelectionStart(), sel_end = GetSelectionEnd();
		wxCharBuffer old = GetTextRaw();
		std::string data(old.data(), sel_start);
		data.append(OPT_GET("Subtitle/Edit Box/Soft Line Break")->GetBool() ? "\\n" : "\\N");
		data.append(old.data() + sel_end, old.length() - sel_end);
		SetTextRaw(data.c_str());

		SetSelection(sel_start + 2, sel_start + 2);
		event.Skip(false);
	}
}

void SubsTextEditCtrl::SetSyntaxStyle(int id, wxFont &font, std::string const& name, wxColor const& default_background) {
	StyleSetFont(id, font);
	StyleSetBold(id, OPT_GET("Colour/Subtitle/Syntax/Bold/" + name)->GetBool());
	StyleSetForeground(id, app_theme::Colour("Subtitle/Syntax/" + name));
	const agi::OptionValue *background = OPT_GET(app_theme::ColourOption("Subtitle/Syntax/Background/" + name));
	if (background->GetType() == agi::OptionType::Color)
		StyleSetBackground(id, to_wx(background->GetColor()));
	else
		StyleSetBackground(id, default_background);
}

void SubsTextEditCtrl::SetStyles() {
	wxFont font = *wxNORMAL_FONT;
	font.SetEncoding(wxFONTENCODING_DEFAULT); // this solves problems with some fonts not working properly
	wxString fontname = FontFace("Subtitle/Edit Box");
	if (!fontname.empty()) font.SetFaceName(fontname);
	font.SetPointSize(OPT_GET("Subtitle/Edit Box/Font Size")->GetInt());

	auto default_background = app_theme::Colour("Subtitle/Background");

	namespace ss = agi::ass::SyntaxStyle;
	SetSyntaxStyle(ss::NORMAL, font, "Normal", default_background);
	SetSyntaxStyle(ss::COMMENT, font, "Comment", default_background);
	SetSyntaxStyle(ss::DRAWING_CMD, font, "Drawing Command", default_background);
	SetSyntaxStyle(ss::DRAWING_X, font, "Drawing X", default_background);
	SetSyntaxStyle(ss::DRAWING_Y, font, "Drawing Y", default_background);
	SetSyntaxStyle(ss::DRAWING_ENDPOINT_X, font, "Drawing X", default_background);
	SetSyntaxStyle(ss::DRAWING_ENDPOINT_Y, font, "Drawing Y", default_background);
	StyleSetUnderline(ss::DRAWING_ENDPOINT_X, OPT_GET("Colour/Subtitle/Syntax/Underline/Drawing Endpoint")->GetBool());
	StyleSetUnderline(ss::DRAWING_ENDPOINT_Y, OPT_GET("Colour/Subtitle/Syntax/Underline/Drawing Endpoint")->GetBool());
	SetSyntaxStyle(ss::OVERRIDE, font, "Brackets", default_background);
	SetSyntaxStyle(ss::PUNCTUATION, font, "Slashes", default_background);
	SetSyntaxStyle(ss::TAG, font, "Tags", default_background);
	SetSyntaxStyle(ss::ERROR, font, "Error", default_background);
	SetSyntaxStyle(ss::PARAMETER, font, "Parameters", default_background);
	SetSyntaxStyle(ss::LINE_BREAK, font, "Line Break", default_background);
	SetSyntaxStyle(ss::KARAOKE_TEMPLATE, font, "Karaoke Template", default_background);
	SetSyntaxStyle(ss::KARAOKE_VARIABLE, font, "Karaoke Variable", default_background);

	SetCaretForeground(StyleGetForeground(ss::NORMAL));
	StyleSetBackground(wxSTC_STYLE_DEFAULT, default_background);

	// Misspelling indicator
	IndicatorSetStyle(0, wxSTC_INDIC_SQUIGGLE);
	IndicatorSetForeground(0, wxColour(255, 0, 0));
}

void SubsTextEditCtrl::UpdateStyle() {
	AssDialogue *diag = context ? context->selectionController->GetActiveLine() : nullptr;
	bool template_line = diag && diag->Comment && (boost::istarts_with(diag->Effect.get(), "template") || boost::istarts_with(diag->Effect.get(), "mixin"));

	tokenized_line = agi::ass::TokenizeDialogueBody(line_text, template_line);
	agi::ass::SplitWords(line_text, tokenized_line);

	cursor_pos = -1;
	UpdateCallTip();

	StartStyling(0);

	if (!OPT_GET("Subtitle/Highlight/Syntax")->GetBool()) {
		SetStyling(line_text.size(), 0);
		return;
	}

	if (line_text.empty()) return;

	SetIndicatorCurrent(0);
	size_t pos = 0;
	for (auto const& style_range : agi::ass::SyntaxHighlight(line_text, tokenized_line, spellchecker.get())) {
		if (style_range.type == agi::ass::SyntaxStyle::SPELLING) {
			SetStyling(style_range.length, agi::ass::SyntaxStyle::NORMAL);
			IndicatorFillRange(pos, style_range.length);
		}
		else {
			SetStyling(style_range.length, style_range.type);
			IndicatorClearRange(pos, style_range.length);
		}
		pos += style_range.length;
	}
}

void SubsTextEditCtrl::UpdateCallTip() {
	if (!OPT_GET("App/Call Tips")->GetBool()) return;

	int pos = GetCurrentPos();
	if (pos == cursor_pos) return;
	cursor_pos = pos;

	agi::Calltip new_calltip = agi::GetCalltip(tokenized_line, line_text, pos);

	if (!new_calltip.text) {
		CallTipCancel();
		return;
	}

	if (!CallTipActive() || calltip_position != new_calltip.tag_position || calltip_text != new_calltip.text)
		CallTipShow(new_calltip.tag_position, wxString::FromUTF8Unchecked(new_calltip.text));

	calltip_position = new_calltip.tag_position;
	calltip_text = new_calltip.text;

	CallTipSetHighlight(new_calltip.highlight_start, new_calltip.highlight_end);
}

void SubsTextEditCtrl::SetTextDirection(agi::TextDirection dir, bool save_option) {
	// TODO: Apply native RTL/BiDi paragraph direction on __WXGTK__ and __WXMAC__.
	const bool changed = (text_direction != dir);
	text_direction = dir;
	if (save_option)
		OPT_SET("Subtitle/Edit Box/Text Direction")->SetString(agi::TextDirectionToString(dir));

	if (changed) {
		wxCommandEvent evt(EVT_SUBS_DIRECTION_CHANGED, GetId());
		evt.SetEventObject(this);
		evt.SetInt(static_cast<int>(text_direction));
		ProcessWindowEvent(evt);
	}
}

void SubsTextEditCtrl::SetTextTo(std::string const& text) {
	SetEvtHandlerEnabled(false);
	Freeze();

	auto insertion_point = GetInsertionPoint();
	if (static_cast<size_t>(insertion_point) > line_text.size())
		line_text = GetTextRaw().data();
	auto old_pos = agi::CharacterCount(std::string_view(line_text).substr(0, insertion_point), 0);
	line_text.clear();

	if (context) {
		context->textSelectionController->SetSelection(0, 0);
		SetTextRaw(text.c_str());
		auto pos = agi::IndexOfCharacter(text, old_pos);
		context->textSelectionController->SetSelection(pos, pos);
	}
	else {
		SetSelection(0, 0);
		SetTextRaw(text.c_str());
		auto pos = agi::IndexOfCharacter(text, old_pos);
		SetSelection(pos, pos);
	}

	SetEvtHandlerEnabled(true);
	Thaw();
}

std::string SubsTextEditCtrl::GetTextUtf8() const {
	wxCharBuffer buf = GetTextRaw();
	return std::string(buf.data(), buf.length());
}

void SubsTextEditCtrl::ClearText() {
	ClearAll();
}

void SubsTextEditCtrl::SetShiftEnterNewline(bool allow) {
	shift_enter_newline = allow;
	if (allow)
		CmdKeyAssign(wxSTC_KEY_RETURN, wxSTC_KEYMOD_SHIFT, wxSTC_CMD_NEWLINE);
	else
		CmdKeyClear(wxSTC_KEY_RETURN, wxSTC_KEYMOD_SHIFT);
}

void SubsTextEditCtrl::InsertTextUtf8(std::string_view text) {
	AddTextRaw(text.data(), static_cast<int>(text.size()));
}

int SubsTextEditCtrl::GetUtf8InsertionPoint() const {
	return GetInsertionPoint();
}

int SubsTextEditCtrl::GetUtf8SelectionStart() const {
	return GetSelectionStart();
}

int SubsTextEditCtrl::GetUtf8SelectionEnd() const {
	return GetSelectionEnd();
}

void SubsTextEditCtrl::SetUtf8InsertionPoint(int pos) {
	SetInsertionPoint(pos);
}

void SubsTextEditCtrl::SetUtf8Selection(int start, int end) {
	RestoreSelection(start, end);
}

bool SubsTextEditCtrl::HasEditorFocus() const {
	return GetSTCFocus();
}

void SubsTextEditCtrl::Paste() {
	std::string data = GetClipboard();

	boost::replace_all(data, "\r\n", "\\N");
	boost::replace_all(data, "\n", "\\N");
	boost::replace_all(data, "\r", "\\N");

	wxCharBuffer old = GetTextRaw();
	data.insert(0, old.data(), GetSelectionStart());
	int sel_start = data.size();
	data.append(old.data() + GetSelectionEnd());

	SetTextRaw(data.c_str());

	SetSelectionStart(sel_start);
	SetSelectionEnd(sel_start);
}

void SubsTextEditCtrl::RestoreSelection(int anchor, int caret) {
	// Not SetSelection: wxStyledTextCtrl implements it as SCI_SETSELECTIONSTART followed by
	// SCI_SETSELECTIONEND, and Scintilla clamps both of those to anchor <= caret. A selection
	// dragged right to left has the anchor at the higher position, so the first message
	// collapsed the range onto the anchor and the second collapsed it onto the caret, which is
	// why restoring only ever worked for selections made left to right. SCI_SETANCHOR and
	// SCI_SETCURRENTPOS each move one end and leave the other alone, so the direction survives.
	SetAnchor(anchor);
	SetCurrentPos(caret);
}

void SubsTextEditCtrl::OnRightDown(wxMouseEvent &event) {
	right_click_pending = true;
	right_click_anchor = GetAnchor();
	right_click_caret = GetCurrentPos();
	right_click_position = PositionFromPoint(event.GetPosition());
	RestoreSelection(right_click_anchor, right_click_caret);
	// Do not pass the click to Scintilla: its native handler can move the caret or
	// discard the selection before WM_CONTEXTMENU opens our existing popup menu.
}

void SubsTextEditCtrl::OnContextMenu(wxContextMenuEvent &event) {
	wxPoint pos = event.GetPosition();
	int activePos;
	if (right_click_pending) {
		activePos = right_click_position;
		RestoreSelection(right_click_anchor, right_click_caret);
		right_click_pending = false;
	}
	else if (pos == wxDefaultPosition)
		activePos = GetCurrentPos();
	else
		activePos = PositionFromPoint(ScreenToClient(pos));
	if (activePos < 0) activePos = GetCurrentPos();

	currentWordPos = GetBoundsOfWordAtPosition(activePos);
	currentWord = line_text.substr(currentWordPos.first, currentWordPos.second);

	wxMenu menu;

	cmd::Command *comment = cmd::get("edit/comment");
	menu.Append(EDIT_MENU_COMMENT, comment->StrMenu(context));
	menu.AppendSeparator();

	if (spellchecker) {
		AddSpellCheckerEntries(menu);

		menu.Append(-1, _("Spell checker language"), GetLanguagesMenu(
			EDIT_MENU_DIC_LANGS,
			to_wx(OPT_GET("Tool/Spell Checker/Language")->GetString()),
			to_wx(spellchecker->GetLanguageList())));
		menu.AppendSeparator();
	}

	AddThesaurusEntries(menu);

	// Standard actions
	menu.Append(EDIT_MENU_CUT, _("Cu&t"))->Enable(GetSelectionStart() - GetSelectionEnd() != 0);
	menu.Append(EDIT_MENU_COPY, _("&Copy"))->Enable(GetSelectionStart() - GetSelectionEnd() != 0);
	menu.Append(EDIT_MENU_PASTE, _("&Paste"))->Enable(CanPaste());
	menu.AppendSeparator();
	menu.Append(EDIT_MENU_SELECT_ALL, _("Select &All"));
	menu.AppendSeparator();

	AddDirectionEntries(menu);

	// Split
	if (context) {
		menu.AppendSeparator();
		menu.Append(EDIT_MENU_SPLIT_PRESERVE, _("Split at cursor (preserve times)"));
		menu.Append(EDIT_MENU_SPLIT_ESTIMATE, _("Split at cursor (estimate times)"));
		cmd::Command *split_video = cmd::get("edit/line/split/video");
		menu.Append(EDIT_MENU_SPLIT_VIDEO, split_video->StrMenu(context))->Enable(split_video->Validate(context));
	}

	PopupMenu(&menu);
}

void SubsTextEditCtrl::OnDoubleClick(wxStyledTextEvent &evt) {
	int pos = evt.GetPosition();
	if (pos == -1 && !tokenized_line.empty()) {
		auto tok = tokenized_line.back();
		SetSelection(line_text.size() - tok.length, line_text.size());
	}
	else {
		auto bounds = GetBoundsOfWordAtPosition(evt.GetPosition());
		if (bounds.second != 0)
			SetSelection(bounds.first, bounds.first + bounds.second);
		else
			evt.Skip();
	}
}

#endif // __WXMSW__

void SubsTextEditCtrl::AddDirectionEntries(wxMenu &menu) {
	auto dirMenu = new wxMenu;
	dirMenu->AppendRadioItem(EDIT_MENU_DIR_AUTO, _("Auto"))->Check(text_direction == agi::TextDirection::Auto);
	dirMenu->AppendRadioItem(EDIT_MENU_DIR_LTR, _("Left-to-Right (LTR)"))->Check(text_direction == agi::TextDirection::LTR);
	dirMenu->AppendRadioItem(EDIT_MENU_DIR_RTL, _("Right-to-Left (RTL)"))->Check(text_direction == agi::TextDirection::RTL);
	menu.Append(-1, _("Text direction"), dirMenu);
}

void SubsTextEditCtrl::AddSpellCheckerEntries(wxMenu &menu) {
	if (currentWord.empty()) return;

	if (spellchecker->CanRemoveWord(currentWord))
		menu.Append(EDIT_MENU_REMOVE_FROM_DICT, fmt_tl("Remove \"%s\" from dictionary", currentWord));

	sugs = spellchecker->GetSuggestions(currentWord);
	if (spellchecker->CheckWord(currentWord)) {
		if (sugs.empty())
			menu.Append(EDIT_MENU_SUGGESTION, _("No spell checker suggestions"))->Enable(false);
		else {
			auto subMenu = new wxMenu;
			for (size_t i = 0; i < sugs.size(); ++i)
				subMenu->Append(EDIT_MENU_SUGGESTIONS + i, to_wx(sugs[i]));

			menu.Append(-1, fmt_tl("Spell checker suggestions for \"%s\"", currentWord), subMenu);
		}
	}
	else {
		if (sugs.empty())
			menu.Append(EDIT_MENU_SUGGESTION, _("No correction suggestions"))->Enable(false);

		for (size_t i = 0; i < sugs.size(); ++i)
			menu.Append(EDIT_MENU_SUGGESTIONS + i, to_wx(sugs[i]));

		menu.Append(EDIT_MENU_ADD_TO_DICT, fmt_tl("Add \"%s\" to dictionary", currentWord))->Enable(spellchecker->CanAddWord(currentWord));
	}
}

void SubsTextEditCtrl::AddThesaurusEntries(wxMenu &menu) {
	if (currentWord.empty()) return;

	auto results = thesaurus->Lookup(currentWord);

	thesSugs.clear();

	if (results.size()) {
		auto thesMenu = new wxMenu;

		int curThesEntry = 0;
		for (auto const& result : results) {
			if (result.second.empty()) {
				thesMenu->Append(EDIT_MENU_THESAURUS_SUGS + curThesEntry, to_wx(result.first));
				thesSugs.push_back(result.first);
				++curThesEntry;
			}
			else {
				auto subMenu = new wxMenu;
				for (auto const& sug : result.second) {
					subMenu->Append(EDIT_MENU_THESAURUS_SUGS + curThesEntry, to_wx(sug));
					thesSugs.push_back(sug);
					++curThesEntry;
				}

				thesMenu->Append(-1, to_wx(result.first), subMenu);
			}
		}

		menu.Append(-1, fmt_tl("Thesaurus suggestions for \"%s\"", currentWord), thesMenu);
	}
	else
		menu.Append(EDIT_MENU_THESAURUS, _("No thesaurus suggestions"))->Enable(false);

	menu.Append(-1, _("Thesaurus language"), GetLanguagesMenu(
		EDIT_MENU_THES_LANGS,
		to_wx(OPT_GET("Tool/Thesaurus/Language")->GetString()),
		to_wx(thesaurus->GetLanguageList())));
	menu.AppendSeparator();
}

wxMenu *SubsTextEditCtrl::GetLanguagesMenu(int base_id, wxString const& curLang, wxArrayString const& langs) {
	auto languageMenu = new wxMenu;
	languageMenu->AppendRadioItem(base_id, _("Disable"))->Check(curLang.empty());

	for (size_t i = 0; i < langs.size(); ++i)
		languageMenu->AppendRadioItem(base_id + i + 1, LocalizedLanguageName(langs[i]))->Check(langs[i] == curLang);

	return languageMenu;
}

void SubsTextEditCtrl::OnUseSuggestion(wxCommandEvent &event) {
	std::string suggestion;
	int sugIdx = event.GetId() - EDIT_MENU_THESAURUS_SUGS;
	if (sugIdx >= 0)
		suggestion = thesSugs[sugIdx];
	else
		suggestion = sugs[event.GetId() - EDIT_MENU_SUGGESTIONS];

	size_t pos;
	while ((pos = suggestion.rfind('(')) != std::string::npos) {
		// If there's only one suggestion for a word it'll be in the form "(noun) word",
		// so we need to trim the "(noun) " part
		if (pos == 0) {
			pos = suggestion.find(')');
			if (pos != std::string::npos) {
				if (pos + 1 < suggestion.size() && suggestion[pos + 1] == ' ') ++pos;
				suggestion.erase(0, pos + 1);
			}
			break;
		}

		// Some replacements have notes about their usage after the word in the
		// form "word (generic term)" that we need to remove (plus the leading space)
		suggestion.resize(pos - 1);
	}

#ifdef __WXMSW__
	ReplaceUtf8Range(currentWordPos.first, currentWordPos.first + currentWordPos.second, suggestion, true, true);
	SetFocus();
#else
	// line_text needs to get cleared before SetTextRaw to ensure it gets reparsed
	std::string new_text;
	swap(line_text, new_text);
	SetTextRaw(new_text.replace(currentWordPos.first, currentWordPos.second, suggestion).c_str());

	SetSelection(currentWordPos.first, currentWordPos.first + suggestion.size());
	SetFocus();
#endif
}

void SubsTextEditCtrl::OnSetDicLanguage(wxCommandEvent &event) {
	std::vector<std::string> langs = spellchecker->GetLanguageList();

	int index = event.GetId() - EDIT_MENU_DIC_LANGS - 1;
	std::string lang;
	if (index >= 0)
		lang = langs[index];

	OPT_SET("Tool/Spell Checker/Language")->SetString(lang);

	UpdateStyle();
}

void SubsTextEditCtrl::OnSetThesLanguage(wxCommandEvent &event) {
	if (!thesaurus) return;

	std::vector<std::string> langs = thesaurus->GetLanguageList();

	int index = event.GetId() - EDIT_MENU_THES_LANGS - 1;
	std::string lang;
	if (index >= 0) lang = langs[index];
	OPT_SET("Tool/Thesaurus/Language")->SetString(lang);

	UpdateStyle();
}

std::pair<int, int> SubsTextEditCtrl::GetBoundsOfWordAtPosition(int pos) {
	int len = 0;
	for (auto const& tok : tokenized_line) {
		if (len + static_cast<int>(tok.length) > pos) {
			if (tok.type == agi::ass::DialogueTokenType::WORD)
				return {len, static_cast<int>(tok.length)};
			return {0, 0};
		}
		len += static_cast<int>(tok.length);
	}

	return {0, 0};
}
