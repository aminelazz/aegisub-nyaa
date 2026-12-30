// Copyright (c) 2026 Aegisub contributors
//
// Permission to use, copy, modify, and distribute this software for any
// purpose with or without fee is hereby granted, provided that the above
// copyright notice and this permission notice appear in all copies.

#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace agi {

enum class TextDirection {
	Auto = 0,
	LTR = 1,
	RTL = 2,
};

TextDirection TextDirectionFromString(std::string_view value);
const char *TextDirectionToString(TextDirection dir);

/// Determine whether an ASS dialogue line's visible text starts with a strong RTL character.
/// Skips properly closed ASS override blocks ({...}) and inline breaks/spaces (\N, \n, \h).
bool DetectAssTextIsRtl(std::string_view utf8_text);

/// Cached O(1) bidirectional offset mapper between UTF-8 byte indices and UTF-16 code unit indices.
class UtfOffsetMap {
	std::string text_;
	std::vector<size_t> utf8_to_utf16_{0};
	std::vector<size_t> utf16_to_utf8_{0};

public:
	UtfOffsetMap() = default;
	explicit UtfOffsetMap(std::string_view utf8_text);

	void SetText(std::string_view utf8_text);

	size_t Utf8ToUtf16(size_t utf8_offset) const;
	size_t Utf16ToUtf8(size_t utf16_offset) const;

	std::pair<size_t, size_t> Utf8RangeToUtf16(size_t start, size_t end) const;
	std::pair<size_t, size_t> Utf16RangeToUtf8(size_t start, size_t end) const;

	size_t Utf8Length() const { return text_.size(); }
	size_t Utf16Length() const { return utf16_to_utf8_.empty() ? 0 : utf16_to_utf8_.size() - 1; }
	std::string_view Text() const { return text_; }
};

} // namespace agi
