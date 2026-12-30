// Copyright (c) 2014, Thomas Goyne <plorkyeran@aegisub.org>
//
// Permission to use, copy, modify, and distribute this software for any
// purpose with or without fee is hereby granted, provided that the above
// copyright notice and this permission notice appear in all copies.
//
// THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
// WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
// ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
// WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
// ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
// OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
//
// Aegisub Project http://www.aegisub.org/

#include "text_selection_controller.h"

#include "subs_edit_ctrl.h"

#include <algorithm>

void TextSelectionController::SetControl(SubsTextEditCtrl *ctrl) {
	if (this->ctrl)
		this->ctrl->Unbind(EVT_SUBS_SELECTION_CHANGED, &TextSelectionController::UpdateUI, this);
	this->ctrl = ctrl;
	if (ctrl)
		ctrl->Bind(EVT_SUBS_SELECTION_CHANGED, &TextSelectionController::UpdateUI, this);
}

TextSelectionController::~TextSelectionController() {
	if (ctrl)
		ctrl->Unbind(EVT_SUBS_SELECTION_CHANGED, &TextSelectionController::UpdateUI, this);
}

#define GET(var, new_value) do { \
	int tmp = new_value;      \
	if (tmp != var) {         \
		var = tmp;            \
		changed = true;       \
	}                         \
} while(false)

void TextSelectionController::UpdateUI(wxCommandEvent&) {
	if (changing || !ctrl) return;

	bool changed = false;
	GET(insertion_point, ctrl->GetUtf8InsertionPoint());
	GET(selection_start, ctrl->GetUtf8SelectionStart());
	GET(selection_end, ctrl->GetUtf8SelectionEnd());
	if (changed) AnnounceSelectionChanged();
}

void TextSelectionController::SetInsertionPoint(int position) {
	changing = true;
	if (selection_start != selection_end && (position == selection_start || position == selection_end)) {
		// Preserve active selection (e.g., DialogSpellChecker::SetWord calls SetSelection then SetInsertionPoint).
		insertion_point = position;
	}
	else {
		selection_start = position;
		selection_end = position;
		insertion_point = position;
		if (ctrl) ctrl->SetUtf8InsertionPoint(position);
	}
	changing = false;
	AnnounceSelectionChanged();
}

void TextSelectionController::SetSelection(int start, int end) {
	changing = true;
	selection_start = std::min(start, end);
	selection_end = std::max(start, end);
	insertion_point = end;
	if (ctrl) ctrl->SetUtf8Selection(start, end);
	changing = false;
	AnnounceSelectionChanged();
}

void TextSelectionController::CommitStagedChanges() {
	if (has_staged_selection) {
		SetSelection(staged_selection_start, staged_selection_end);
		has_staged_selection = false;
	}
}
